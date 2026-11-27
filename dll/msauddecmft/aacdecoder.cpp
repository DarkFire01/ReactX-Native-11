/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-4 AAC low complexity decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "aacdecoder.hpp"

#include <math.h>

constexpr double AacPi = 3.14159265358979323846;

/* Marks a channel whose window history was reset */
constexpr UINT32 AacNoShape = 0xff;

enum AacElement : UINT32
{
    AacElementSingle = 0,
    AacElementPair = 1,
    AacElementCoupling = 2,
    AacElementLfe = 3,
    AacElementData = 4,
    AacElementProgram = 5,
    AacElementFill = 6,
    AacElementEnd = 7,
};

enum AacCodebook : UINT32
{
    AacBookZero = 0,
    AacBookEscape = 11,
    AacBookReserved = 12,
    AacBookNoise = 13,
    AacBookIntensityOut = 14,
    AacBookIntensity = 15,
};

/* Shape of each spectral codebook: values per codeword, whether signs are coded apart, and the largest value */
struct AacBookShape
{
    UINT8 Dimension;
    BOOLEAN IsUnsigned;
    UINT8 Largest;
};

static const AacBookShape AacBookShapes[12] =
{
    { 0, FALSE, 0 }, { 4, FALSE, 1 }, { 4, FALSE, 1 }, { 4, TRUE, 2 }, { 4, TRUE, 2 }, { 2, FALSE, 4 },
    { 2, FALSE, 4 }, { 2, TRUE, 7 }, { 2, TRUE, 7 }, { 2, TRUE, 12 }, { 2, TRUE, 12 }, { 2, TRUE, 16 },
};

/* Tables computed once: |q|^(4/3), the windows, and the transform twiddles */
struct AacSharedTables
{
    float PowerTable[8192];
    float SineLong[1024];
    float SineShort[128];
    float KbdLong[1024];
    float KbdShort[128];
    float PreLong[512][2];
    float PostLong[512][2];
    float PreShort[64][2];
    float PostShort[64][2];
    float FftLong[256][2];
    float FftShort[32][2];
};

static AacSharedTables AacTables;
static INIT_ONCE AacTablesOnce = INIT_ONCE_STATIC_INIT;

static
double
AacBesselI0(
    _In_ double X)
{
    double Sum = 1.0;
    double Term = 1.0;
    UINT32 Index;

    for (Index = 1; Index < 50; Index++)
    {
        Term *= (X / (2.0 * Index)) * (X / (2.0 * Index));
        Sum += Term;
    }

    return Sum;
}

/* Rising half of the Kaiser Bessel derived window of length 2 * Half */
static
VOID
AacMakeKbd(
    _Out_writes_(Half) float* Window,
    _In_ UINT32 Half,
    _In_ double Alpha)
{
    std::vector<double> Kernel(Half + 1);
    double Total = 0;
    double Running = 0;
    UINT32 Index;

    for (Index = 0; Index <= Half; Index++)
    {
        double Ratio = (2.0 * Index / Half) - 1.0;

        Kernel[Index] = AacBesselI0(AacPi * Alpha * sqrt(1.0 - Ratio * Ratio));
        Total += Kernel[Index];
    }

    for (Index = 0; Index < Half; Index++)
    {
        Running += Kernel[Index];
        Window[Index] = (float)sqrt(Running / Total);
    }
}

static
VOID
AacMakeTwiddles(
    _In_ UINT32 Length,
    _Out_writes_(Length / 4) float (*Pre)[2],
    _Out_writes_(Length / 4) float (*Post)[2],
    _Out_writes_(Length / 8) float (*Fft)[2])
{
    UINT32 Half = Length / 2;
    UINT32 Quarter = Length / 4;
    UINT32 Index;

    for (Index = 0; Index < Quarter; Index++)
    {
        double Angle = -AacPi * (4.0 * Index + 1.0) / (4.0 * Half);

        Pre[Index][0] = (float)cos(Angle);
        Pre[Index][1] = (float)sin(Angle);
        Angle = -AacPi * Index / Half;
        Post[Index][0] = (float)cos(Angle);
        Post[Index][1] = (float)sin(Angle);
    }

    for (Index = 0; Index < Quarter / 2; Index++)
    {
        double Angle = -2.0 * AacPi * Index / Quarter;

        Fft[Index][0] = (float)cos(Angle);
        Fft[Index][1] = (float)sin(Angle);
    }
}

static
BOOL
CALLBACK
AacBuildTables(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID* Context)
{
    UINT32 Index;

    for (Index = 0; Index < 8192; Index++)
        AacTables.PowerTable[Index] = (float)pow((double)Index, 4.0 / 3.0);

    for (Index = 0; Index < 1024; Index++)
        AacTables.SineLong[Index] = (float)sin(AacPi / 2048.0 * (Index + 0.5));
    for (Index = 0; Index < 128; Index++)
        AacTables.SineShort[Index] = (float)sin(AacPi / 256.0 * (Index + 0.5));

    AacMakeKbd(AacTables.KbdLong, 1024, 4.0);
    AacMakeKbd(AacTables.KbdShort, 128, 6.0);
    AacMakeTwiddles(2048, AacTables.PreLong, AacTables.PostLong, AacTables.FftLong);
    AacMakeTwiddles(256, AacTables.PreShort, AacTables.PostShort, AacTables.FftShort);
    return TRUE;
}

/* In place radix 2 transform of Count complex values, forward direction */
static
VOID
AacFft(
    _Inout_updates_(Count) float (*Data)[2],
    _In_ UINT32 Count,
    _In_reads_(Count / 2) const float (*Twiddles)[2])
{
    UINT32 Span;
    UINT32 Index;
    UINT32 Other = 0;

    for (Index = 1; Index < Count; Index++)
    {
        UINT32 Bit = Count >> 1;

        while (Other & Bit)
        {
            Other ^= Bit;
            Bit >>= 1;
        }
        Other |= Bit;

        if (Index < Other)
        {
            float Real = Data[Index][0];
            float Imaginary = Data[Index][1];

            Data[Index][0] = Data[Other][0];
            Data[Index][1] = Data[Other][1];
            Data[Other][0] = Real;
            Data[Other][1] = Imaginary;
        }
    }

    for (Span = 1; Span < Count; Span <<= 1)
    {
        UINT32 Step = Count / (2 * Span);
        UINT32 Start;

        for (Start = 0; Start < Count; Start += 2 * Span)
        {
            for (Index = 0; Index < Span; Index++)
            {
                const float* Twiddle = Twiddles[Index * Step];
                float* Low = Data[Start + Index];
                float* High = Data[Start + Index + Span];
                float Real = High[0] * Twiddle[0] - High[1] * Twiddle[1];
                float Imaginary = High[0] * Twiddle[1] + High[1] * Twiddle[0];

                High[0] = Low[0] - Real;
                High[1] = Low[1] - Imaginary;
                Low[0] += Real;
                Low[1] += Imaginary;
            }
        }
    }
}

/*
 * Inverse MDCT of Half coefficients into 2 * Half samples, without the 2/N factor. It runs a DCT-IV
 * through a quarter length complex FFT and unfolds the result.
 */
static
VOID
AacInverseMdct(
    _In_reads_(Half) const float* Input,
    _Out_writes_(2 * Half) float* Output,
    _In_ UINT32 Half)
{
    float Work[512][2];
    float Folded[1024];
    BOOLEAN IsLong = (Half == 1024);
    const float (*Pre)[2] = IsLong ? AacTables.PreLong : AacTables.PreShort;
    const float (*Post)[2] = IsLong ? AacTables.PostLong : AacTables.PostShort;
    UINT32 Quarter = Half / 2;
    UINT32 Index;

    for (Index = 0; Index < Quarter; Index++)
    {
        float Real = Input[2 * Index];
        float Imaginary = Input[Half - 1 - 2 * Index];

        Work[Index][0] = Real * Pre[Index][0] - Imaginary * Pre[Index][1];
        Work[Index][1] = Real * Pre[Index][1] + Imaginary * Pre[Index][0];
    }

    AacFft(Work, Quarter, IsLong ? AacTables.FftLong : AacTables.FftShort);

    for (Index = 0; Index < Quarter; Index++)
    {
        float Real = Work[Index][0] * Post[Index][0] - Work[Index][1] * Post[Index][1];
        float Imaginary = Work[Index][0] * Post[Index][1] + Work[Index][1] * Post[Index][0];

        Folded[2 * Index] = Real;
        Folded[Half - 1 - 2 * Index] = -Imaginary;
    }

    for (Index = 0; Index < Half / 2; Index++)
        Output[Index] = Folded[Index + Half / 2];
    for (Index = Half / 2; Index < 3 * Half / 2; Index++)
        Output[Index] = -Folded[3 * Half / 2 - 1 - Index];
    for (Index = 3 * Half / 2; Index < 2 * Half; Index++)
        Output[Index] = -Folded[Index - 3 * Half / 2];
}

/* Reads one canonical Huffman codeword and returns its symbol, or -1 */
static
INT32
AacReadSymbol(
    _Inout_ AudBitReader& Reader,
    _In_ const AacHuffmanBook& Book)
{
    UINT32 Code = 0;
    UINT32 First = 0;
    UINT32 Base = 0;
    UINT32 Length;

    for (Length = 0; Length < Book.MaxLength; Length++)
    {
        UINT32 Count = Book.Counts[Length];

        Code = (Code << 1) | Reader.ReadBit();
        if (Code - First < Count)
        {
            UINT32 Slot = Base + Code - First;

            if (Book.IsWide)
                return static_cast<const UINT16*>(Book.Symbols)[Slot];
            return static_cast<const UINT8*>(Book.Symbols)[Slot];
        }

        Base += Count;
        First = (First + Count) << 1;
    }

    return -1;
}

UINT32
AacChannelsFromConfig(
    _In_ UINT32 ChannelConfig)
{
    static const UINT8 Counts[8] = { 0, 1, 2, 3, 4, 5, 6, 8 };

    return ChannelConfig < 8 ? Counts[ChannelConfig] : 0;
}

static
UINT32
AacReadObjectType(
    _Inout_ AudBitReader& Reader)
{
    UINT32 Type = Reader.Read(5);

    if (Type == 31)
        Type = 32 + Reader.Read(6);

    return Type;
}

static
UINT32
AacReadRate(
    _Inout_ AudBitReader& Reader,
    _Out_ UINT32* Index)
{
    *Index = Reader.Read(4);
    if (*Index == 15)
        return Reader.Read(24);

    return AacRateFromIndex(*Index);
}

BOOLEAN
AacParseStreamConfig(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ AacStreamConfig* Config)
{
    AudBitReader Reader(Data, Size);

    return AacReadStreamConfig(Reader, TRUE, Config);
}

BOOLEAN
AacReadStreamConfig(
    _Inout_ AudBitReader& Reader,
    _In_ BOOLEAN AllowExtension,
    _Out_ AacStreamConfig* Config)
{
    UINT32 ExtensionIndex = 0;
    UINT32 ExtensionRate = 0;

    ZeroMemory(Config, sizeof(*Config));
    Config->ObjectType = AacReadObjectType(Reader);
    Config->SampleRate = AacReadRate(Reader, &Config->SampleRateIndex);
    Config->ChannelConfig = Reader.Read(4);

    if (Config->ObjectType == AacObjectSbr || Config->ObjectType == AacObjectPs)
    {
        Config->HasSbr = TRUE;
        Config->HasPs = (Config->ObjectType == AacObjectPs);
        ExtensionRate = AacReadRate(Reader, &ExtensionIndex);
        Config->ObjectType = AacReadObjectType(Reader);
    }

    if (Reader.HasFailed() || Config->ObjectType != AacObjectLowComplexity)
        return FALSE;

    /* GASpecificConfig: only 1024 sample frames without a core coder are handled */
    if (Reader.Read(1) != 0 || Reader.Read(1) != 0)
        return FALSE;
    Reader.Read(1);

    if (Config->ChannelConfig == 0 || Config->ChannelConfig > 7)
        return FALSE;
    if (Config->SampleRateIndex >= 13)
        return FALSE;

    /* An implicit SBR signal can follow the core configuration */
    if (AllowExtension && !Config->HasSbr && Reader.GetRemaining() >= 16 && Reader.Read(11) == 0x2b7)
    {
        if (AacReadObjectType(Reader) == AacObjectSbr && Reader.Read(1) != 0)
        {
            Config->HasSbr = TRUE;
            ExtensionRate = AacReadRate(Reader, &ExtensionIndex);
            if (Reader.GetRemaining() >= 12 && Reader.Read(11) == 0x548 && Reader.Read(1) != 0)
                Config->HasPs = TRUE;
        }
    }

    Config->Channels = AacChannelsFromConfig(Config->ChannelConfig);
    Config->OutputRate = Config->HasSbr && ExtensionRate != 0 ? ExtensionRate : Config->SampleRate;
    return TRUE;
}

BOOLEAN
AacParseAdtsHeader(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ AacAdtsHeader* Header)
{
    AudBitReader Reader(Data, Size);
    UINT32 ProtectionAbsent;

    ZeroMemory(Header, sizeof(*Header));
    if (Size < 7 || Reader.Read(12) != 0xfff)
        return FALSE;

    Reader.Read(1);
    if (Reader.Read(2) != 0)
        return FALSE;

    ProtectionAbsent = Reader.Read(1);
    Header->ObjectType = Reader.Read(2) + 1;
    Header->SampleRateIndex = Reader.Read(4);
    Reader.Read(1);
    Header->ChannelConfig = Reader.Read(3);
    Reader.Read(4);
    Header->FrameLength = Reader.Read(13);
    Reader.Read(11);
    Header->RawBlocks = Reader.Read(2);
    Header->HeaderLength = ProtectionAbsent ? 7 : 9;

    if (Header->SampleRateIndex >= 13 || Header->FrameLength < Header->HeaderLength)
        return FALSE;

    return TRUE;
}

AacDecoder::AacDecoder()
{
    InitOnceExecuteOnce(&AacTablesOnce, AacBuildTables, nullptr, nullptr);
    ZeroMemory(Channels, sizeof(Channels));
    ZeroMemory(MsUsed, sizeof(MsUsed));
}

VOID
AacDecoder::Configure(
    _In_ UINT32 NewSampleRateIndex)
{
    SampleRateIndex = NewSampleRateIndex;
    Reset();
}

VOID
AacDecoder::Reset()
{
    UINT32 Index;

    for (Index = 0; Index < AacMaxChannels; Index++)
    {
        ZeroMemory(Channels[Index].Overlap, sizeof(Channels[Index].Overlap));
        ZeroMemory(Channels[Index].Output, sizeof(Channels[Index].Output));
        Channels[Index].PreviousShape = AacNoShape;
    }

    DecodedChannels = 0;
}

UINT32
AacDecoder::NextRandom()
{
    RandomState = RandomState * 1664525u + 1013904223u;
    return RandomState;
}

BOOLEAN
AacDecoder::ReadIcsInfo(
    _Inout_ AudBitReader& Reader,
    _Out_ IcsInfo* Info)
{
    UINT32 Grouping;
    UINT32 Index;

    ZeroMemory(Info, sizeof(*Info));
    if (Reader.Read(1) != 0)
        return FALSE;

    Info->WindowSequence = Reader.Read(2);
    Info->WindowShape = Reader.Read(1);

    if (Info->WindowSequence == EightShort)
    {
        Info->MaxSfb = Reader.Read(4);
        Grouping = Reader.Read(7);
        Info->Windows = 8;
        Info->WindowGroups = 1;
        Info->GroupLength[0] = 1;

        /* A set bit joins the next window to the current group */
        for (Index = 0; Index < 7; Index++)
        {
            if (Grouping & (0x40 >> Index))
            {
                Info->GroupLength[Info->WindowGroups - 1]++;
            }
            else
            {
                Info->GroupLength[Info->WindowGroups] = 1;
                Info->WindowGroups++;
            }
        }

        Info->Bands = AacShortBands(SampleRateIndex);
    }
    else
    {
        Info->MaxSfb = Reader.Read(6);
        Info->Windows = 1;
        Info->WindowGroups = 1;
        Info->GroupLength[0] = 1;

        /* Prediction belongs to the main profile */
        if (Reader.Read(1) != 0)
            return FALSE;

        Info->Bands = AacLongBands(SampleRateIndex);
    }

    return Info->MaxSfb <= Info->Bands.Count && !Reader.HasFailed();
}

BOOLEAN
AacDecoder::ReadSections(
    _Inout_ AudBitReader& Reader,
    _Inout_ Channel& Target)
{
    const IcsInfo& Info = Target.Info;
    UINT32 LengthBits = (Info.WindowSequence == EightShort) ? 3 : 5;
    UINT32 Escape = (1u << LengthBits) - 1;
    UINT32 Group;

    for (Group = 0; Group < Info.WindowGroups; Group++)
    {
        UINT32 Band = 0;

        while (Band < Info.MaxSfb)
        {
            UINT32 Book = Reader.Read(4);
            UINT32 Length = 0;
            UINT32 Increment;

            if (Book == AacBookReserved)
                return FALSE;

            do
            {
                Increment = Reader.Read(LengthBits);
                Length += Increment;
                if (Reader.HasFailed())
                    return FALSE;
            } while (Increment == Escape);

            if (Band + Length > Info.MaxSfb)
                return FALSE;

            while (Length-- > 0)
                Target.Codebooks[Group][Band++] = (UINT8)Book;
        }
    }

    return TRUE;
}

BOOLEAN
AacDecoder::ReadScalefactors(
    _Inout_ AudBitReader& Reader,
    _In_ UINT32 GlobalGain,
    _Inout_ Channel& Target)
{
    const IcsInfo& Info = Target.Info;
    INT32 Scalefactor = (INT32)GlobalGain;
    INT32 Position = 0;
    INT32 Noise = (INT32)GlobalGain - 90;
    BOOLEAN IsFirstNoise = TRUE;
    UINT32 Group;
    UINT32 Band;
    INT32 Delta;

    for (Group = 0; Group < Info.WindowGroups; Group++)
    {
        for (Band = 0; Band < Info.MaxSfb; Band++)
        {
            switch (Target.Codebooks[Group][Band])
            {
                case AacBookZero:
                    Target.Scalefactors[Group][Band] = 0;
                    break;

                case AacBookIntensity:
                case AacBookIntensityOut:
                    Delta = AacReadSymbol(Reader, AacScalefactorBook);
                    if (Delta < 0)
                        return FALSE;
                    Position += Delta - 60;
                    Target.Scalefactors[Group][Band] = Position;
                    break;

                case AacBookNoise:
                    if (IsFirstNoise)
                    {
                        Noise += (INT32)Reader.Read(9) - 256;
                        IsFirstNoise = FALSE;
                    }
                    else
                    {
                        Delta = AacReadSymbol(Reader, AacScalefactorBook);
                        if (Delta < 0)
                            return FALSE;
                        Noise += Delta - 60;
                    }
                    Target.Scalefactors[Group][Band] = Noise;
                    break;

                default:
                    Delta = AacReadSymbol(Reader, AacScalefactorBook);
                    if (Delta < 0)
                        return FALSE;
                    Scalefactor += Delta - 60;
                    if (Scalefactor < 0 || Scalefactor > 255)
                        return FALSE;
                    Target.Scalefactors[Group][Band] = Scalefactor;
                    break;
            }
        }
    }

    return !Reader.HasFailed();
}

BOOLEAN
AacDecoder::ReadTns(
    _Inout_ AudBitReader& Reader,
    _Inout_ Channel& Target)
{
    BOOLEAN IsShort = (Target.Info.WindowSequence == EightShort);
    UINT32 Window;

    for (Window = 0; Window < Target.Info.Windows; Window++)
    {
        UINT32 Count = Reader.Read(IsShort ? 1 : 2);
        UINT32 Resolution = 0;
        UINT32 Index;

        Target.Tns.FilterCount[Window] = Count;
        if (Count != 0)
            Resolution = Reader.Read(1);

        for (Index = 0; Index < Count; Index++)
        {
            TnsFilter& Filter = Target.Tns.Filters[Window][Index];
            UINT32 CoefficientBits;
            double Positive;
            double Negative;
            UINT32 Order;

            Filter.Length = Reader.Read(IsShort ? 4 : 6);
            Filter.Order = Reader.Read(IsShort ? 3 : 5);
            if (Filter.Order == 0)
                continue;

            Filter.IsDownward = Reader.Read(1) != 0;
            CoefficientBits = 3 + Resolution - Reader.Read(1);

            /* Inverse quantization of the reflection coefficients, then the step up to direct form */
            Positive = ((1 << (Resolution + 2)) - 0.5) / (AacPi / 2.0);
            Negative = ((1 << (Resolution + 2)) + 0.5) / (AacPi / 2.0);
            {
                double Reflection[32];
                double Direct[33] = { 1.0 };
                double Scratch[33];
                UINT32 Step;
                UINT32 Inner;

                for (Order = 0; Order < Filter.Order; Order++)
                {
                    INT32 Code = (INT32)Reader.Read(CoefficientBits);

                    if (Code & (1 << (CoefficientBits - 1)))
                        Code -= 1 << CoefficientBits;
                    Reflection[Order] = sin(Code / (Code >= 0 ? Positive : Negative));
                }

                for (Step = 1; Step <= Filter.Order; Step++)
                {
                    for (Inner = 1; Inner < Step; Inner++)
                        Scratch[Inner] = Direct[Inner] + Reflection[Step - 1] * Direct[Step - Inner];
                    for (Inner = 1; Inner < Step; Inner++)
                        Direct[Inner] = Scratch[Inner];
                    Direct[Step] = Reflection[Step - 1];
                }

                for (Order = 0; Order < Filter.Order; Order++)
                    Filter.Coefficients[Order] = (float)Direct[Order + 1];
            }
        }
    }

    return !Reader.HasFailed();
}

BOOLEAN
AacDecoder::ReadSpectrum(
    _Inout_ AudBitReader& Reader,
    _Inout_ Channel& Target,
    _Out_writes_(AacFrameLength) INT32* Quantized)
{
    const IcsInfo& Info = Target.Info;
    const UINT16* Offsets = Info.Bands.Offsets;
    UINT32 WindowSize = (Info.Windows == 8) ? 128 : AacFrameLength;
    UINT32 WindowBase = 0;
    UINT32 Group;
    UINT32 Band;

    ZeroMemory(Quantized, AacFrameLength * sizeof(*Quantized));

    for (Group = 0; Group < Info.WindowGroups; Group++)
    {
        UINT32 GroupWindows = Info.GroupLength[Group];

        for (Band = 0; Band < Info.MaxSfb; Band++)
        {
            UINT32 Book = Target.Codebooks[Group][Band];
            const AacBookShape& Shape = AacBookShapes[Book < 12 ? Book : 0];
            UINT32 Width = Offsets[Band + 1] - Offsets[Band];
            UINT32 Total = Width * GroupWindows;
            UINT32 Index;

            if (Book == AacBookZero || Book >= AacBookNoise)
                continue;

            /* Within a group the coefficients of a band run window after window */
            for (Index = 0; Index < Total; Index += Shape.Dimension)
            {
                INT32 Values[4];
                INT32 Symbol = AacReadSymbol(Reader, AacSpectrumBooks[Book]);
                UINT32 Modulus = Shape.IsUnsigned ? Shape.Largest + 1u : 2u * Shape.Largest + 1u;
                UINT32 Part;

                if (Symbol < 0)
                    return FALSE;

                for (Part = Shape.Dimension; Part-- > 0;)
                {
                    Values[Part] = (INT32)(Symbol % Modulus);
                    Symbol /= Modulus;
                    if (!Shape.IsUnsigned)
                        Values[Part] -= Shape.Largest;
                }

                if (Shape.IsUnsigned)
                {
                    for (Part = 0; Part < Shape.Dimension; Part++)
                    {
                        if (Values[Part] != 0 && Reader.ReadBit())
                            Values[Part] = -Values[Part];
                    }
                }

                if (Book == AacBookEscape)
                {
                    for (Part = 0; Part < 2; Part++)
                    {
                        UINT32 Prefix = 4;
                        INT32 Magnitude;

                        if (Values[Part] != 16 && Values[Part] != -16)
                            continue;

                        while (Reader.ReadBit())
                        {
                            if (++Prefix > 12)
                                return FALSE;
                        }

                        Magnitude = (INT32)((1u << Prefix) + Reader.Read(Prefix));
                        Values[Part] = Values[Part] < 0 ? -Magnitude : Magnitude;
                    }
                }

                for (Part = 0; Part < Shape.Dimension; Part++)
                {
                    UINT32 Position = Index + Part;
                    UINT32 Window = WindowBase + Position / Width;
                    UINT32 Bin = Offsets[Band] + Position % Width;

                    Quantized[Window * WindowSize + Bin] = Values[Part];
                }
            }
        }

        WindowBase += GroupWindows;
    }

    return !Reader.HasFailed();
}

VOID
AacDecoder::Dequantize(
    _In_reads_(AacFrameLength) const INT32* Quantized,
    _Inout_ Channel& Target)
{
    const IcsInfo& Info = Target.Info;
    const UINT16* Offsets = Info.Bands.Offsets;
    UINT32 WindowSize = (Info.Windows == 8) ? 128 : AacFrameLength;
    UINT32 Window = 0;
    UINT32 Group;
    UINT32 Band;
    UINT32 Bin;

    ZeroMemory(Target.Spectrum, sizeof(Target.Spectrum));

    for (Group = 0; Group < Info.WindowGroups; Group++)
    {
        UINT32 Member;

        for (Member = 0; Member < Info.GroupLength[Group]; Member++, Window++)
        {
            for (Band = 0; Band < Info.MaxSfb; Band++)
            {
                UINT32 Book = Target.Codebooks[Group][Band];
                float Gain;

                if (Book == AacBookZero || Book >= AacBookNoise)
                    continue;

                Gain = (float)pow(2.0, 0.25 * (Target.Scalefactors[Group][Band] - 100));
                for (Bin = Offsets[Band]; Bin < Offsets[Band + 1]; Bin++)
                {
                    INT32 Value = Quantized[Window * WindowSize + Bin];
                    INT32 Magnitude = Value < 0 ? -Value : Value;
                    float Scaled = AacTables.PowerTable[Magnitude < 8192 ? Magnitude : 8191] * Gain;

                    Target.Spectrum[Window * WindowSize + Bin] = Value < 0 ? -Scaled : Scaled;
                }
            }
        }
    }
}

VOID
AacDecoder::FillNoise(
    _Inout_ Channel& Target,
    _In_ UINT32 Group,
    _In_ UINT32 Band,
    _In_opt_ const float* Shared)
{
    const IcsInfo& Info = Target.Info;
    UINT32 WindowSize = (Info.Windows == 8) ? 128 : AacFrameLength;
    UINT32 Start = Info.Bands.Offsets[Band];
    UINT32 End = Info.Bands.Offsets[Band + 1];
    UINT32 First = 0;
    UINT32 Member;
    UINT32 Bin;

    for (Member = 0; Member < Group; Member++)
        First += Info.GroupLength[Member];

    for (Member = 0; Member < Info.GroupLength[Group]; Member++)
    {
        float* Values = &Target.Spectrum[(First + Member) * WindowSize];
        double Energy = 0;
        double Scale;

        for (Bin = Start; Bin < End; Bin++)
        {
            if (Shared != nullptr)
                Values[Bin] = Shared[(First + Member) * WindowSize + Bin];
            else
                Values[Bin] = (float)(INT32)NextRandom();
            Energy += (double)Values[Bin] * Values[Bin];
        }

        if (Energy <= 0)
            continue;

        Scale = pow(2.0, 0.25 * Target.Scalefactors[Group][Band]) / sqrt(Energy);
        for (Bin = Start; Bin < End; Bin++)
            Values[Bin] = (float)(Values[Bin] * Scale);
    }
}

VOID
AacDecoder::ApplyStereo(
    _Inout_ Channel& Left,
    _Inout_ Channel& Right,
    _In_ UINT32 MsMaskPresent)
{
    const IcsInfo& Info = Right.Info;
    UINT32 WindowSize = (Info.Windows == 8) ? 128 : AacFrameLength;
    UINT32 Window = 0;
    UINT32 Group;
    UINT32 Band;
    UINT32 Bin;

    for (Group = 0; Group < Info.WindowGroups; Group++)
    {
        UINT32 Member;

        for (Member = 0; Member < Info.GroupLength[Group]; Member++, Window++)
        {
            float* L = &Left.Spectrum[Window * WindowSize];
            float* R = &Right.Spectrum[Window * WindowSize];

            for (Band = 0; Band < Info.MaxSfb; Band++)
            {
                UINT32 Start = Info.Bands.Offsets[Band];
                UINT32 End = Info.Bands.Offsets[Band + 1];
                UINT32 RightBook = Right.Codebooks[Group][Band];
                BOOLEAN IsMarked = (MsMaskPresent == 1 && MsUsed[Group][Band]);
                BOOLEAN IsMs = (MsMaskPresent == 2) || IsMarked;

                if (RightBook == AacBookIntensity || RightBook == AacBookIntensityOut)
                {
                    float Scale = (float)pow(0.5, 0.25 * Right.Scalefactors[Group][Band]);

                    /* With a per band mask, a marked band inverts the intensity direction */
                    if ((RightBook == AacBookIntensityOut) != (IsMarked != FALSE))
                        Scale = -Scale;
                    for (Bin = Start; Bin < End; Bin++)
                        R[Bin] = L[Bin] * Scale;
                    continue;
                }

                if (!IsMs || RightBook == AacBookNoise || Left.Codebooks[Group][Band] == AacBookNoise)
                    continue;

                for (Bin = Start; Bin < End; Bin++)
                {
                    float Mid = L[Bin];
                    float Side = R[Bin];

                    L[Bin] = Mid + Side;
                    R[Bin] = Mid - Side;
                }
            }
        }
    }
}

VOID
AacDecoder::ApplyTns(
    _Inout_ Channel& Target)
{
    const IcsInfo& Info = Target.Info;
    BOOLEAN IsShort = (Info.WindowSequence == EightShort);
    UINT32 WindowSize = IsShort ? 128 : AacFrameLength;
    UINT32 Limit = AacTnsMaxBands(SampleRateIndex, IsShort);
    UINT32 MaxOrder = IsShort ? 7 : 12;
    UINT32 Window;

    if (Limit > Info.MaxSfb)
        Limit = Info.MaxSfb;

    for (Window = 0; Window < Info.Windows; Window++)
    {
        UINT32 Bottom = Info.Bands.Count;
        UINT32 Index;

        for (Index = 0; Index < Target.Tns.FilterCount[Window]; Index++)
        {
            const TnsFilter& Filter = Target.Tns.Filters[Window][Index];
            UINT32 Top = Bottom;
            UINT32 Order = Filter.Order < MaxOrder ? Filter.Order : MaxOrder;
            float State[20] = {};
            float* Values;
            INT32 Start;
            INT32 End;
            INT32 Step;
            INT32 Count;

            Bottom = (Top > Filter.Length) ? Top - Filter.Length : 0;
            if (Order == 0)
                continue;

            Start = Info.Bands.Offsets[Bottom < Limit ? Bottom : Limit];
            End = Info.Bands.Offsets[Top < Limit ? Top : Limit];
            Count = End - Start;
            if (Count <= 0)
                continue;

            Values = &Target.Spectrum[Window * WindowSize];
            Step = 1;
            if (Filter.IsDownward)
            {
                Step = -1;
                Start = End - 1;
            }

            /* All pole filter running over the spectrum */
            while (Count-- > 0)
            {
                float Value = Values[Start];
                UINT32 Tap;

                for (Tap = 0; Tap < Order; Tap++)
                    Value -= Filter.Coefficients[Tap] * State[Tap];
                for (Tap = Order - 1; Tap > 0; Tap--)
                    State[Tap] = State[Tap - 1];
                State[0] = Value;
                Values[Start] = Value;
                Start += Step;
            }
        }
    }
}

VOID
AacDecoder::Synthesize(
    _Inout_ Channel& Target)
{
    const IcsInfo& Info = Target.Info;
    const float* LongNow = Info.WindowShape ? AacTables.KbdLong : AacTables.SineLong;
    const float* LongBefore;
    const float* ShortNow = Info.WindowShape ? AacTables.KbdShort : AacTables.SineShort;
    const float* ShortBefore;
    const float Scale = 1.0f / (1024.0f * 32768.0f);
    UINT32 Before = (Target.PreviousShape == AacNoShape) ? Info.WindowShape : Target.PreviousShape;
    float Time[2048];
    float Block[256];
    UINT32 Index;

    /* The first frame after a reset has no history, so its own shape stands in for the previous one */
    LongBefore = Before ? AacTables.KbdLong : AacTables.SineLong;
    ShortBefore = Before ? AacTables.KbdShort : AacTables.SineShort;

    if (Info.WindowSequence == EightShort)
    {
        UINT32 Window;

        ZeroMemory(Time, sizeof(Time));
        for (Window = 0; Window < 8; Window++)
        {
            const float* Rising = (Window == 0) ? ShortBefore : ShortNow;
            float* Placed = &Time[448 + 128 * Window];

            AacInverseMdct(&Target.Spectrum[128 * Window], Block, 128);

            /* The short transforms carry the 2/N factor of their own length */
            for (Index = 0; Index < 128; Index++)
            {
                Placed[Index] += Block[Index] * Rising[Index] * 8.0f;
                Placed[128 + Index] += Block[128 + Index] * ShortNow[127 - Index] * 8.0f;
            }
        }
    }
    else
    {
        AacInverseMdct(Target.Spectrum, Time, 1024);

        if (Info.WindowSequence == LongStop)
        {
            for (Index = 0; Index < 448; Index++)
                Time[Index] = 0;
            for (Index = 448; Index < 576; Index++)
                Time[Index] *= ShortBefore[Index - 448];
        }
        else
        {
            for (Index = 0; Index < 1024; Index++)
                Time[Index] *= LongBefore[Index];
        }

        if (Info.WindowSequence == LongStart)
        {
            for (Index = 1472; Index < 1600; Index++)
                Time[Index] *= ShortNow[1599 - Index];
            for (Index = 1600; Index < 2048; Index++)
                Time[Index] = 0;
        }
        else
        {
            for (Index = 1024; Index < 2048; Index++)
                Time[Index] *= LongNow[2047 - Index];
        }
    }

    for (Index = 0; Index < 1024; Index++)
    {
        Target.Output[Index] = (Time[Index] + Target.Overlap[Index]) * Scale;
        Target.Overlap[Index] = Time[1024 + Index];
    }

    Target.PreviousShape = Info.WindowShape;
}

BOOLEAN
AacDecoder::ReadChannelStream(
    _Inout_ AudBitReader& Reader,
    _In_ BOOLEAN CommonWindow,
    _Inout_ Channel& Target)
{
    INT32 Quantized[AacFrameLength];
    UINT32 PulseOffsets[4];
    UINT32 PulseAmplitudes[4];
    UINT32 PulseCount = 0;
    UINT32 PulseBin = 0;
    UINT32 GlobalGain = Reader.Read(8);
    UINT32 Index;

    if (!CommonWindow && !ReadIcsInfo(Reader, &Target.Info))
        return FALSE;

    if (!ReadSections(Reader, Target) || !ReadScalefactors(Reader, GlobalGain, Target))
        return FALSE;

    /* Pulse data, only for long windows, is added to the quantized values */
    if (Reader.Read(1))
    {
        if (Target.Info.WindowSequence == EightShort)
            return FALSE;

        PulseCount = Reader.Read(2) + 1;
        PulseBin = Reader.Read(6);
        if (PulseBin >= Target.Info.Bands.Count)
            return FALSE;

        PulseBin = Target.Info.Bands.Offsets[PulseBin];
        for (Index = 0; Index < PulseCount; Index++)
        {
            PulseOffsets[Index] = Reader.Read(5);
            PulseAmplitudes[Index] = Reader.Read(4);
        }
    }

    Target.HasTns = Reader.Read(1) != 0;
    if (Target.HasTns && !ReadTns(Reader, Target))
        return FALSE;

    /* Gain control belongs to the scalable sample rate profile */
    if (Reader.Read(1) != 0)
        return FALSE;
    if (!ReadSpectrum(Reader, Target, Quantized))
        return FALSE;

    for (Index = 0; Index < PulseCount; Index++)
    {
        PulseBin += PulseOffsets[Index];
        if (PulseBin >= AacFrameLength)
            return FALSE;
        if (Quantized[PulseBin] > 0)
            Quantized[PulseBin] += (INT32)PulseAmplitudes[Index];
        else
            Quantized[PulseBin] -= (INT32)PulseAmplitudes[Index];
    }

    Dequantize(Quantized, Target);
    return TRUE;
}

BOOLEAN
AacDecoder::SkipProgramConfig(
    _Inout_ AudBitReader& Reader)
{
    UINT32 Front;
    UINT32 Side;
    UINT32 Back;
    UINT32 Lfe;
    UINT32 Data;
    UINT32 Coupling;

    Reader.Skip(4 + 2 + 4);
    Front = Reader.Read(4);
    Side = Reader.Read(4);
    Back = Reader.Read(4);
    Lfe = Reader.Read(2);
    Data = Reader.Read(3);
    Coupling = Reader.Read(4);

    if (Reader.Read(1))
        Reader.Skip(4);
    if (Reader.Read(1))
        Reader.Skip(4);
    if (Reader.Read(1))
        Reader.Skip(3);

    Reader.Skip(5 * (Front + Side + Back) + 4 * (Lfe + Data) + 5 * Coupling);
    Reader.AlignToByte();
    Reader.Skip(8 * Reader.Read(8));
    return !Reader.HasFailed();
}

BOOLEAN
AacDecoder::DecodeBlock(
    _Inout_ AudBitReader& Reader)
{
    UINT32 Next = 0;

    for (;;)
    {
        UINT32 Element = Reader.Read(3);
        UINT32 Count;

        if (Reader.HasFailed())
            return FALSE;
        if (Element == AacElementEnd)
            break;

        switch (Element)
        {
            case AacElementSingle:
            case AacElementLfe:
                if (Next >= AacMaxChannels)
                    return FALSE;

                Reader.Skip(4);
                if (!ReadChannelStream(Reader, FALSE, Channels[Next]))
                    return FALSE;

                for (UINT32 Group = 0; Group < Channels[Next].Info.WindowGroups; Group++)
                {
                    for (UINT32 Band = 0; Band < Channels[Next].Info.MaxSfb; Band++)
                    {
                        if (Channels[Next].Codebooks[Group][Band] == AacBookNoise)
                            FillNoise(Channels[Next], Group, Band, nullptr);
                    }
                }

                if (Channels[Next].HasTns)
                    ApplyTns(Channels[Next]);
                Synthesize(Channels[Next]);
                Next++;
                break;

            case AacElementPair:
            {
                if (Next + 2 > AacMaxChannels)
                    return FALSE;

                Channel& Left = Channels[Next];
                Channel& Right = Channels[Next + 1];
                BOOLEAN CommonWindow;
                UINT32 MsMaskPresent = 0;

                Reader.Skip(4);
                CommonWindow = Reader.Read(1) != 0;
                if (CommonWindow)
                {
                    if (!ReadIcsInfo(Reader, &Left.Info))
                        return FALSE;

                    Right.Info = Left.Info;
                    MsMaskPresent = Reader.Read(2);
                    if (MsMaskPresent == 3)
                        return FALSE;

                    if (MsMaskPresent == 1)
                    {
                        for (UINT32 Group = 0; Group < Left.Info.WindowGroups; Group++)
                        {
                            for (UINT32 Band = 0; Band < Left.Info.MaxSfb; Band++)
                                MsUsed[Group][Band] = (UINT8)Reader.Read(1);
                        }
                    }
                }

                if (!ReadChannelStream(Reader, CommonWindow, Left) || !ReadChannelStream(Reader, CommonWindow, Right))
                    return FALSE;

                for (UINT32 Group = 0; Group < Left.Info.WindowGroups; Group++)
                {
                    for (UINT32 Band = 0; Band < Left.Info.MaxSfb; Band++)
                    {
                        if (Left.Codebooks[Group][Band] == AacBookNoise)
                            FillNoise(Left, Group, Band, nullptr);
                    }
                }

                for (UINT32 Group = 0; Group < Right.Info.WindowGroups; Group++)
                {
                    for (UINT32 Band = 0; Band < Right.Info.MaxSfb; Band++)
                    {
                        BOOLEAN IsMs = CommonWindow && ((MsMaskPresent == 2) || (MsMaskPresent == 1 && MsUsed[Group][Band]));
                        BOOLEAN IsShared = IsMs && Left.Codebooks[Group][Band] == AacBookNoise;

                        /* Both noise under M/S means the same noise for both channels */
                        if (Right.Codebooks[Group][Band] == AacBookNoise)
                            FillNoise(Right, Group, Band, IsShared ? Left.Spectrum : nullptr);
                    }
                }

                if (CommonWindow)
                    ApplyStereo(Left, Right, MsMaskPresent);

                if (Left.HasTns)
                    ApplyTns(Left);
                if (Right.HasTns)
                    ApplyTns(Right);
                Synthesize(Left);
                Synthesize(Right);
                Next += 2;
                break;
            }

            case AacElementData:
                Reader.Skip(4);
                {
                    BOOLEAN Align = Reader.Read(1) != 0;

                    Count = Reader.Read(8);
                    if (Count == 255)
                        Count += Reader.Read(8);
                    if (Align)
                        Reader.AlignToByte();
                    Reader.Skip(8 * (SIZE_T)Count);
                }
                break;

            case AacElementProgram:
                if (!SkipProgramConfig(Reader))
                    return FALSE;
                break;

            case AacElementFill:
                /* Extension payloads such as SBR are not decoded here */
                Count = Reader.Read(4);
                if (Count == 15)
                    Count += Reader.Read(8) - 1;
                Reader.Skip(8 * (SIZE_T)Count);
                break;

            default:
                return FALSE;
        }

        if (Reader.HasFailed())
            return FALSE;
    }

    DecodedChannels = Next;
    return TRUE;
}
