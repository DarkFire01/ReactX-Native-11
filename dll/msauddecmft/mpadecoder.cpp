/*
 * PROJECT:     ReactX Media Foundation audio decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MPEG-1 and MPEG-2 audio layer I and II decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mpadecoder.hpp"

#include <math.h>

constexpr double MpaPi = 3.14159265358979323846;

/* Kilobits per second by bitrate index; the second MPEG-2 row serves layers II and III */
static const UINT16 MpaBitrates[4][15] =
{
    { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
};

static const UINT32 MpaRates[3] = { 44100, 48000, 32000 };

/* Layer II quantization classes: levels, and the bits of a grouped triple or of one sample */
struct MpaQuantClass
{
    UINT32 Levels;
    UINT8 Bits;
    BOOLEAN IsGrouped;
};

static const MpaQuantClass MpaClasses[17] =
{
    { 3, 5, TRUE }, { 5, 7, TRUE }, { 7, 3, FALSE }, { 9, 10, TRUE }, { 15, 4, FALSE }, { 31, 5, FALSE },
    { 63, 6, FALSE }, { 127, 7, FALSE }, { 255, 8, FALSE }, { 511, 9, FALSE }, { 1023, 10, FALSE },
    { 2047, 11, FALSE }, { 4095, 12, FALSE }, { 8191, 13, FALSE }, { 16383, 14, FALSE }, { 32767, 15, FALSE },
    { 65535, 16, FALSE },
};

/* The class each allocation code selects, for the rows the allocation tables are made of */
struct MpaAllocationRow
{
    UINT8 Bits;
    UINT8 Classes[15];
};

static const MpaAllocationRow MpaRowWide = { 4, { 0, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 } };
static const MpaAllocationRow MpaRowMiddle = { 4, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16 } };
static const MpaAllocationRow MpaRowNarrow = { 3, { 0, 1, 2, 3, 4, 5, 16 } };
static const MpaAllocationRow MpaRowTop = { 2, { 0, 1, 16 } };
static const MpaAllocationRow MpaRowLowRate = { 4, { 0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } };
static const MpaAllocationRow MpaRowLowRateNarrow = { 3, { 0, 1, 3, 4, 5, 6, 7 } };
static const MpaAllocationRow MpaRowHalfRate = { 4, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 } };
static const MpaAllocationRow MpaRowHalfRateTop = { 2, { 0, 1, 3 } };

struct MpaAllocationTable
{
    UINT32 Limit;
    const MpaAllocationRow* Rows[32];
};

#define MPA_ROWS3(Row) Row, Row, Row
#define MPA_ROWS4(Row) Row, Row, Row, Row

static const MpaAllocationTable MpaTableHigh =
{
    27,
    {
        MPA_ROWS3(&MpaRowWide), MPA_ROWS4(&MpaRowMiddle), MPA_ROWS4(&MpaRowMiddle), MPA_ROWS4(&MpaRowNarrow),
        MPA_ROWS4(&MpaRowNarrow), MPA_ROWS4(&MpaRowNarrow), MPA_ROWS4(&MpaRowTop),
    },
};

static const MpaAllocationTable MpaTableHighWide =
{
    30,
    {
        MPA_ROWS3(&MpaRowWide), MPA_ROWS4(&MpaRowMiddle), MPA_ROWS4(&MpaRowMiddle), MPA_ROWS4(&MpaRowNarrow),
        MPA_ROWS4(&MpaRowNarrow), MPA_ROWS4(&MpaRowNarrow), MPA_ROWS4(&MpaRowTop), MPA_ROWS3(&MpaRowTop),
    },
};

static const MpaAllocationTable MpaTableLow =
{
    8,
    { &MpaRowLowRate, &MpaRowLowRate, MPA_ROWS3(&MpaRowLowRateNarrow), MPA_ROWS3(&MpaRowLowRateNarrow) },
};

static const MpaAllocationTable MpaTableLowWide =
{
    12,
    {
        &MpaRowLowRate, &MpaRowLowRate, MPA_ROWS4(&MpaRowLowRateNarrow), MPA_ROWS4(&MpaRowLowRateNarrow),
        &MpaRowLowRateNarrow, &MpaRowLowRateNarrow,
    },
};

static const MpaAllocationTable MpaTableHalfRate =
{
    30,
    {
        MPA_ROWS4(&MpaRowHalfRate), MPA_ROWS4(&MpaRowLowRateNarrow), MPA_ROWS3(&MpaRowLowRateNarrow),
        MPA_ROWS4(&MpaRowHalfRateTop), MPA_ROWS4(&MpaRowHalfRateTop), MPA_ROWS4(&MpaRowHalfRateTop),
        MPA_ROWS4(&MpaRowHalfRateTop), MPA_ROWS3(&MpaRowHalfRateTop),
    },
};

/*
 * First half of the synthesis window of ISO/IEC 11172-3 in units of 2^-16. The second half mirrors it,
 * negated everywhere except at the multiples of 64.
 */
static const INT32 MpaWindowHalf[257] =
{
    0, -1, -1, -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -4, -4, -5, -5, -6, -7, -7, -8, -9, -10, -11, -13, -14,
    -16, -17, -19, -21, -24, -26, -29, -31, -35, -38, -41, -45, -49, -53, -58, -63, -68, -73, -79, -85, -91, -97,
    -104, -111, -117, -125, -132, -139, -147, -154, -161, -169, -176, -183, -190, -196, -202, -208, 213, 218, 222,
    225, 227, 228, 228, 227, 224, 221, 215, 208, 200, 189, 177, 163, 146, 127, 106, 83, 57, 29, -2, -36, -72, -111,
    -153, -197, -244, -294, -347, -401, -459, -519, -581, -645, -711, -779, -848, -919, -991, -1064, -1137, -1210,
    -1283, -1356, -1428, -1498, -1567, -1634, -1698, -1759, -1817, -1870, -1919, -1962, -2001, -2032, -2057,
    -2075, -2085, -2087, -2080, -2063, 2037, 2000, 1952, 1893, 1822, 1739, 1644, 1535, 1414, 1280, 1131, 970, 794,
    605, 402, 185, -45, -288, -545, -814, -1095, -1388, -1692, -2006, -2330, -2663, -3004, -3351, -3705, -4063,
    -4425, -4788, -5153, -5517, -5879, -6237, -6589, -6935, -7271, -7597, -7910, -8209, -8491, -8755, -8998,
    -9219, -9416, -9585, -9727, -9838, -9916, -9959, -9966, -9935, -9863, -9750, -9592, -9389, -9139, -8840,
    -8492, -8092, -7640, -7134, 6574, 5959, 5288, 4561, 3776, 2935, 2037, 1082, 70, -998, -2122, -3300, -4533,
    -5818, -7154, -8540, -9975, -11455, -12980, -14548, -16155, -17799, -19478, -21189, -22929, -24694, -26482,
    -28289, -30112, -31947, -33791, -35640, -37489, -39336, -41176, -43006, -44821, -46617, -48390, -50137,
    -51853, -53534, -55178, -56778, -58333, -59838, -61289, -62684, -64019, -65290, -66494, -67629, -68692,
    -69679, -70590, -71420, -72169, -72835, -73415, -73908, -74313, -74630, -74856, -74992, 75038,
};

struct MpaSharedTables
{
    float Window[512];
    float Matrix[64][32];
    float Scalefactors[64];
};

static MpaSharedTables MpaTables;
static INIT_ONCE MpaTablesOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
MpaBuildTables(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID* Context)
{
    UINT32 Index;
    UINT32 Band;

    for (Index = 0; Index <= 256; Index++)
    {
        float Value = MpaWindowHalf[Index] / 65536.0f;

        MpaTables.Window[Index] = Value;
        if (Index != 0 && Index != 256)
            MpaTables.Window[512 - Index] = (Index % 64 == 0) ? Value : -Value;
    }

    for (Index = 0; Index < 64; Index++)
    {
        for (Band = 0; Band < 32; Band++)
            MpaTables.Matrix[Index][Band] = (float)cos((16.0 + Index) * (2.0 * Band + 1.0) * MpaPi / 64.0);
    }

    for (Index = 0; Index < 63; Index++)
        MpaTables.Scalefactors[Index] = (float)(2.0 * pow(2.0, -(double)Index / 3.0));
    MpaTables.Scalefactors[63] = 0;
    return TRUE;
}

BOOLEAN
MpaParseHeader(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _Out_ MpaFrameHeader* Header)
{
    UINT32 Word;
    UINT32 BitrateIndex;
    UINT32 RateIndex;
    UINT32 Row;

    ZeroMemory(Header, sizeof(*Header));
    if (Size < 4)
        return FALSE;

    Word = ((UINT32)Data[0] << 24) | ((UINT32)Data[1] << 16) | ((UINT32)Data[2] << 8) | Data[3];
    if ((Word >> 21) != 0x7ff)
        return FALSE;

    Header->Version = (Word >> 19) & 3;
    Header->Layer = 4 - ((Word >> 17) & 3);
    Header->HasCrc = ((Word >> 16) & 1) == 0;
    BitrateIndex = (Word >> 12) & 15;
    RateIndex = (Word >> 10) & 3;
    Header->Padding = (Word >> 9) & 1;
    Header->Mode = (Word >> 6) & 3;
    Header->ModeExtension = (Word >> 4) & 3;

    /* Free format and the reserved values are not decodable here */
    if (Header->Version == 1 || Header->Layer == 4 || BitrateIndex == 0 || BitrateIndex == 15 || RateIndex == 3)
        return FALSE;

    if (Header->Version == MpaVersion1)
        Row = (Header->Layer == 1) ? 0 : 1;
    else
        Row = (Header->Layer == 1) ? 2 : 3;

    /* MPEG-1 layer III has its own bitrate row */
    if (Header->Version == MpaVersion1 && Header->Layer == 3)
    {
        static const UINT16 Layer3[15] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };

        Header->Bitrate = Layer3[BitrateIndex] * 1000u;
    }
    else
    {
        Header->Bitrate = MpaBitrates[Row][BitrateIndex] * 1000u;
    }

    Header->SampleRate = MpaRates[RateIndex];
    if (Header->Version == MpaVersion2)
        Header->SampleRate /= 2;
    else if (Header->Version == MpaVersion25)
        Header->SampleRate /= 4;

    Header->Channels = (Header->Mode == MpaModeMono) ? 1 : 2;
    if (Header->Layer == 1)
    {
        Header->FrameBytes = (12 * Header->Bitrate / Header->SampleRate + Header->Padding) * 4;
        Header->Samples = 384;
    }
    else if (Header->Layer == 2 || Header->Version == MpaVersion1)
    {
        Header->FrameBytes = 144 * Header->Bitrate / Header->SampleRate + Header->Padding;
        Header->Samples = 1152;
    }
    else
    {
        Header->FrameBytes = 72 * Header->Bitrate / Header->SampleRate + Header->Padding;
        Header->Samples = 576;
    }

    return Header->FrameBytes > 4;
}

MpaDecoder::MpaDecoder()
{
    InitOnceExecuteOnce(&MpaTablesOnce, MpaBuildTables, nullptr, nullptr);
    Reset();
}

VOID
MpaDecoder::Reset()
{
    ZeroMemory(History, sizeof(History));
    ZeroMemory(HistoryStart, sizeof(HistoryStart));
    ZeroMemory(Output, sizeof(Output));
}

VOID
MpaDecoder::Synthesize(
    _In_ UINT32 Channel,
    _In_reads_(32) const float* Subbands,
    _Out_writes_(32) float* Samples)
{
    float* Values = History[Channel];
    UINT32 Start;
    UINT32 Index;
    UINT32 Band;

    /* The 1024 entry history is a ring; the newest 64 values go in front of the oldest */
    Start = (HistoryStart[Channel] + 1024 - 64) % 1024;
    HistoryStart[Channel] = Start;
    for (Index = 0; Index < 64; Index++)
    {
        float Sum = 0;

        for (Band = 0; Band < 32; Band++)
            Sum += MpaTables.Matrix[Index][Band] * Subbands[Band];
        Values[(Start + Index) % 1024] = Sum;
    }

    for (Index = 0; Index < 32; Index++)
    {
        float Sum = 0;
        UINT32 Step;

        /* Each output sample takes eight pairs of history values through the window */
        for (Step = 0; Step < 8; Step++)
        {
            Sum += Values[(Start + Step * 128 + Index) % 1024] * MpaTables.Window[Step * 64 + Index];
            Sum += Values[(Start + Step * 128 + 96 + Index) % 1024] * MpaTables.Window[Step * 64 + 32 + Index];
        }

        Samples[Index] = Sum;
    }
}

BOOLEAN
MpaDecoder::DecodeLayer1(
    _Inout_ AudBitReader& Reader,
    _In_ const MpaFrameHeader& Header)
{
    UINT32 Allocation[2][32] = {};
    UINT32 Scale[2][32] = {};
    UINT32 Channels = Header.Channels;
    UINT32 Bound = (Header.Mode == MpaModeJoint) ? 4 * (Header.ModeExtension + 1) : 32;
    UINT32 Channel;
    UINT32 Band;
    UINT32 Slot;

    for (Band = 0; Band < 32; Band++)
    {
        for (Channel = 0; Channel < Channels; Channel++)
        {
            if (Band < Bound || Channel == 0)
                Allocation[Channel][Band] = Reader.Read(4);
            else
                Allocation[Channel][Band] = Allocation[0][Band];

            if (Allocation[Channel][Band] == 15)
                return FALSE;
        }
    }

    for (Band = 0; Band < 32; Band++)
    {
        for (Channel = 0; Channel < Channels; Channel++)
        {
            if (Allocation[Channel][Band] != 0)
                Scale[Channel][Band] = Reader.Read(6);
        }
    }

    for (Slot = 0; Slot < 12; Slot++)
    {
        float Subbands[2][32] = {};

        for (Band = 0; Band < 32; Band++)
        {
            float Shared = 0;

            for (Channel = 0; Channel < Channels; Channel++)
            {
                UINT32 Bits = Allocation[Channel][Band] + 1;
                UINT32 Levels = (1u << Bits) - 1;

                if (Allocation[Channel][Band] == 0)
                    continue;

                /* Above the bound both channels share one sample, scaled per channel */
                if (Band < Bound || Channel == 0)
                    Shared = (2.0f * Reader.Read(Bits) - (float)(Levels - 1)) / (float)Levels;

                Subbands[Channel][Band] = Shared * MpaTables.Scalefactors[Scale[Channel][Band]];
            }
        }

        for (Channel = 0; Channel < Channels; Channel++)
            Synthesize(Channel, Subbands[Channel], &Output[Channel][Slot * 32]);
    }

    return !Reader.HasFailed();
}

BOOLEAN
MpaDecoder::DecodeLayer2(
    _Inout_ AudBitReader& Reader,
    _In_ const MpaFrameHeader& Header)
{
    const MpaAllocationTable* Table;
    UINT32 Allocation[2][32] = {};
    UINT32 Selection[2][32] = {};
    UINT32 Scale[2][32][3] = {};
    UINT32 Channels = Header.Channels;
    UINT32 Bound;
    UINT32 Channel;
    UINT32 Band;
    UINT32 Granule;

    if (Header.Version != MpaVersion1)
    {
        Table = &MpaTableHalfRate;
    }
    else
    {
        UINT32 PerChannel = Header.Bitrate / 1000 / Channels;

        if (PerChannel >= 56 && (PerChannel <= 80 || Header.SampleRate == 48000))
            Table = &MpaTableHigh;
        else if (PerChannel >= 96)
            Table = &MpaTableHighWide;
        else if (Header.SampleRate == 32000)
            Table = &MpaTableLowWide;
        else
            Table = &MpaTableLow;
    }

    Bound = (Header.Mode == MpaModeJoint) ? 4 * (Header.ModeExtension + 1) : Table->Limit;
    if (Bound > Table->Limit)
        Bound = Table->Limit;

    for (Band = 0; Band < Table->Limit; Band++)
    {
        UINT32 Bits = Table->Rows[Band]->Bits;

        for (Channel = 0; Channel < Channels; Channel++)
        {
            if (Band < Bound || Channel == 0)
                Allocation[Channel][Band] = Reader.Read(Bits);
            else
                Allocation[Channel][Band] = Allocation[0][Band];
        }
    }

    for (Band = 0; Band < Table->Limit; Band++)
    {
        for (Channel = 0; Channel < Channels; Channel++)
        {
            if (Allocation[Channel][Band] != 0)
                Selection[Channel][Band] = Reader.Read(2);
        }
    }

    /* The selection says which of the three parts share a scalefactor */
    for (Band = 0; Band < Table->Limit; Band++)
    {
        for (Channel = 0; Channel < Channels; Channel++)
        {
            UINT32* Parts = Scale[Channel][Band];

            if (Allocation[Channel][Band] == 0)
                continue;

            switch (Selection[Channel][Band])
            {
                case 0:
                    Parts[0] = Reader.Read(6);
                    Parts[1] = Reader.Read(6);
                    Parts[2] = Reader.Read(6);
                    break;
                case 1:
                    Parts[0] = Parts[1] = Reader.Read(6);
                    Parts[2] = Reader.Read(6);
                    break;
                case 2:
                    Parts[0] = Parts[1] = Parts[2] = Reader.Read(6);
                    break;
                default:
                    Parts[0] = Reader.Read(6);
                    Parts[1] = Parts[2] = Reader.Read(6);
                    break;
            }
        }
    }

    for (Granule = 0; Granule < 12; Granule++)
    {
        float Subbands[2][3][32] = {};
        float Shared[3][32] = {};
        UINT32 Part = Granule / 4;
        UINT32 Triple;

        for (Band = 0; Band < Table->Limit; Band++)
        {
            for (Channel = 0; Channel < Channels; Channel++)
            {
                const MpaQuantClass* Class;
                UINT32 Codes[3];
                UINT32 Index;

                if (Allocation[Channel][Band] == 0)
                    continue;

                Class = &MpaClasses[Table->Rows[Band]->Classes[Allocation[Channel][Band] - 1]];

                if (Band >= Bound && Channel == 1)
                {
                    for (Index = 0; Index < 3; Index++)
                        Subbands[1][Index][Band] = Shared[Index][Band] * MpaTables.Scalefactors[Scale[1][Band][Part]];
                    continue;
                }

                if (Class->IsGrouped)
                {
                    UINT32 Group = Reader.Read(Class->Bits);

                    for (Index = 0; Index < 3; Index++)
                    {
                        Codes[Index] = Group % Class->Levels;
                        Group /= Class->Levels;
                    }
                }
                else
                {
                    for (Index = 0; Index < 3; Index++)
                        Codes[Index] = Reader.Read(Class->Bits);
                }

                for (Index = 0; Index < 3; Index++)
                {
                    float Value = (2.0f * Codes[Index] - (float)(Class->Levels - 1)) / (float)Class->Levels;

                    Shared[Index][Band] = Value;
                    Subbands[Channel][Index][Band] = Value * MpaTables.Scalefactors[Scale[Channel][Band][Part]];
                }
            }
        }

        for (Triple = 0; Triple < 3; Triple++)
        {
            for (Channel = 0; Channel < Channels; Channel++)
                Synthesize(Channel, Subbands[Channel][Triple], &Output[Channel][(Granule * 3 + Triple) * 32]);
        }
    }

    return !Reader.HasFailed();
}

BOOLEAN
MpaDecoder::DecodeFrame(
    _In_reads_bytes_(Size) const UINT8* Data,
    _In_ SIZE_T Size,
    _In_ const MpaFrameHeader& Header)
{
    AudBitReader Reader(Data, Size);

    Reader.Skip(32);
    if (Header.HasCrc)
        Reader.Skip(16);

    if (Header.Layer == 1)
        return DecodeLayer1(Reader, Header);
    if (Header.Layer == 2)
        return DecodeLayer2(Reader, Header);

    return FALSE;
}
