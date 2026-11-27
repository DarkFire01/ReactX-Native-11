/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Picture types, slices, SEI and rate control
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "avcencoder.hpp"

#include <math.h>
#include <stdio.h>

/* user_data_unregistered identifiers of the two SEI messages on the first IDR picture */
static const UINT8 AvcEncoderInfoUuid[16] =
{
    0x52, 0x58, 0x48, 0x32, 0x36, 0x34, 0x45, 0x4e, 0x9a, 0x61, 0x0c, 0x47, 0x8e, 0x15, 0xd2, 0x03,
};

static const UINT8 AvcEncoderSettingsUuid[16] =
{
    0x52, 0x58, 0x48, 0x32, 0x36, 0x34, 0x53, 0x54, 0xb4, 0x2f, 0x71, 0x9c, 0x3d, 0x86, 0x5e, 0x10,
};

VOID
AvcEncoder::Start(
    _In_ const AVC_SETTINGS& NewSettings)
{
    Settings = NewSettings;
    WidthInMbs = (Settings.Width + 15) / 16;
    HeightInMbs = (Settings.Height + 15) / 16;
    MbInfo.assign((SIZE_T)WidthInMbs * HeightInMbs, AVC_MB_INFO());

    Queue.clear();
    Plan.clear();
    DecodeTimes.clear();
    InputCount = 0;
    CodedCount = 0;
    Anchors[0].reset();
    Anchors[1].reset();
    Scratch.reset();

    NeedIdr = TRUE;
    NeedSei = TRUE;
    FramesSinceIdr = 0;
    FrameNum = 0;
    LastRefFrameNum = 0;
    IdrPicId = 0;
    CurrentQp = Settings.Qp;
    CodedFrames = 0;
    AverageBits = 0;
}

VOID
AvcEncoder::PushFrame(
    _In_ std::unique_ptr<AvcPicture> Source,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _In_ BOOLEAN ForceKey)
{
    QUEUED_FRAME Frame;

    Frame.Source = std::move(Source);
    Frame.Time = Time;
    Frame.Duration = Duration;
    Frame.ForceKey = ForceKey;
    Queue.push_back(std::move(Frame));
    DecodeTimes.push_back(Time);
    InputCount++;
}

VOID
AvcEncoder::Flush()
{
    Queue.clear();
    Plan.clear();
    DecodeTimes.clear();
    InputCount = 0;
    CodedCount = 0;
    NeedIdr = TRUE;
    NeedSei = TRUE;
    FramesSinceIdr = 0;
}

BOOLEAN
AvcEncoder::PlanGroup(
    _In_ BOOLEAN Drain)
{
    PLANNED_PICTURE Picture;
    SIZE_T Count;
    SIZE_T Index;

    if (NeedIdr || Queue[0].ForceKey || (Settings.GopSize != 0 && FramesSinceIdr >= Settings.GopSize))
    {
        Picture.Index = 0;
        Picture.Type = AvcPictureIdr;
        Picture.DisplayIndex = 0;
        Plan.push_back(Picture);
        GroupSize = 1;
        FramesSinceIdr = 0;
        return TRUE;
    }

    /* A GOP ends on a P picture and a forced key frame starts the next one */
    Count = Settings.BFrames;
    if (Settings.GopSize != 0 && FramesSinceIdr + Count + 1 > Settings.GopSize)
        Count = Settings.GopSize - FramesSinceIdr - 1;
    for (Index = 1; Index <= Count && Index < Queue.size(); Index++)
    {
        if (Queue[Index].ForceKey)
        {
            Count = Index - 1;
            break;
        }
    }

    if (Count >= Queue.size())
    {
        if (!Drain)
            return FALSE;
        Count = Queue.size() - 1;
    }

    Picture.Index = Count;
    Picture.Type = AvcPictureP;
    Picture.DisplayIndex = FramesSinceIdr + (UINT)Count;
    Plan.push_back(Picture);
    for (Index = 0; Index < Count; Index++)
    {
        Picture.Index = Index;
        Picture.Type = AvcPictureB;
        Picture.DisplayIndex = FramesSinceIdr + (UINT)Index;
        Plan.push_back(Picture);
    }

    GroupSize = Count + 1;
    return TRUE;
}

VOID
AvcEncoder::Encode(
    _In_ BOOLEAN Drain,
    _Inout_ std::deque<AVC_SAMPLE>& Out)
{
    UINT Delay = Settings.Lookahead + Settings.BFrames;
    PLANNED_PICTURE Next;
    SIZE_T Index;

    for (;;)
    {
        if (Plan.empty())
        {
            if (Queue.empty() || !PlanGroup(Drain))
                return;
        }

        /* Output lags the input by the lookahead, counted in coding order */
        if (!Drain && CodedCount + Delay >= InputCount)
            return;

        Next = Plan.front();
        Plan.pop_front();
        EncodePicture(Queue[Next.Index], Next.Type, Next.DisplayIndex, Out);
        CodedCount++;

        if (Plan.empty())
        {
            for (Index = 0; Index < GroupSize; Index++)
                Queue.pop_front();
            FramesSinceIdr += (UINT)GroupSize;
        }
    }
}

VOID
AvcEncoder::WriteSliceHeader(
    _Inout_ AvcBitWriter& Bits,
    _In_ const PICTURE_CONTEXT& Picture,
    _In_ UINT FirstMb,
    _In_ UINT PocLsb)
{
    static const UINT SliceTypes[3] = { 7, 5, 6 };
    BOOLEAN IsReference = (Picture.Type != AvcPictureB);

    Bits.WriteUe(FirstMb);
    Bits.WriteUe(SliceTypes[Picture.Type]);
    Bits.WriteUe(Settings.PpsId);
    Bits.WriteBits(FrameNum, 8);
    if (Picture.Type == AvcPictureIdr)
        Bits.WriteUe(IdrPicId);
    if (Settings.HasReordering)
        Bits.WriteBits(PocLsb, 8);

    if (Picture.Type == AvcPictureB)
    {
        /* Spatial direct, never used since no macroblock is direct or skipped */
        Bits.WriteBits(1, 1);
    }

    if (Picture.Type != AvcPictureIdr)
    {
        /* One active reference per list, whatever the picture parameter set defaults to */
        Bits.WriteBits(1, 1);
        Bits.WriteUe(0);
        if (Picture.Type == AvcPictureB)
            Bits.WriteUe(0);

        /* ref_pic_list_modification */
        Bits.WriteBits(0, 1);
        if (Picture.Type == AvcPictureB)
            Bits.WriteBits(0, 1);
    }

    if (IsReference)
    {
        /* IDR: no_output_of_prior_pics and long_term_reference; otherwise the sliding window */
        if (Picture.Type == AvcPictureIdr)
            Bits.WriteBits(0, 2);
        else
            Bits.WriteBits(0, 1);
    }

    Bits.WriteSe((INT)Picture.Qp - 26);

    /* Deblock everywhere except across slice boundaries */
    if (Settings.HasDeblockingControl)
    {
        Bits.WriteUe(2);
        Bits.WriteSe(0);
        Bits.WriteSe(0);
    }
}

static
VOID
AvcAppendUserData(
    _Inout_ std::vector<UINT8>& Out,
    _In_reads_(16) const UINT8* Uuid,
    _In_z_ PCSTR Text)
{
    AvcBitWriter Bits;
    SIZE_T Size = 16 + strlen(Text) + 1;
    SIZE_T Index;

    /* payload_type 5, then the size with 0xFF extension bytes */
    Bits.WriteBits(5, 8);
    for (Index = Size; Index >= 255; Index -= 255)
        Bits.WriteBits(255, 8);
    Bits.WriteBits((UINT32)Index, 8);

    for (Index = 0; Index < 16; Index++)
        Bits.WriteBits(Uuid[Index], 8);
    for (Index = 0; Text[Index] != 0; Index++)
        Bits.WriteBits((UINT8)Text[Index], 8);
    Bits.WriteBits(0, 8);

    Bits.WriteTrailingBits();
    AvcAppendNal(Out, 0, 6, Bits.GetBytes());
}

VOID
AvcEncoder::WriteSeiMessages(
    _Inout_ std::vector<UINT8>& Out)
{
    CHAR Text[320];

    AvcAppendUserData(Out, AvcEncoderInfoUuid, "ReactX H.264 Encoder 1.0");

    sprintf_s(Text,
              "h:%u w:%u fps:%.3f pf:%u lvl:%u b:%u bqp:%u gop:%u slc:%u rc:%u qp:%u rate:%u ref:%u cabac:0 aud:1 lat:%u",
              Settings.Height, Settings.Width, (double)Settings.FrameRateNum / Settings.FrameRateDen, Settings.ProfileIdc,
              Settings.LevelIdc, Settings.BFrames, Settings.BQpOffset, Settings.GopSize, Settings.SliceCount,
              Settings.IsConstantQp ? 3 : 0, CurrentQp, Settings.Bitrate, Settings.NumRefFrames,
              Settings.Lookahead == 0 ? 1 : 0);
    AvcAppendUserData(Out, AvcEncoderSettingsUuid, Text);
}

UINT
AvcEncoder::ChooseQp(
    _In_ AVC_PICTURE_TYPE Type)
{
    UINT Qp = CurrentQp;

    if (Type == AvcPictureB && !Settings.IsConstantQp)
        Qp += Settings.BQpOffset;

    if (Qp < Settings.MinQp)
        Qp = Settings.MinQp;
    if (Qp > Settings.MaxQp)
        Qp = Settings.MaxQp;
    return Qp > 51 ? 51 : Qp;
}

VOID
AvcEncoder::UpdateRateControl(
    _In_ AVC_PICTURE_TYPE Type,
    _In_ SIZE_T Bits)
{
    double Target;
    double Normalized;
    double Ratio;
    INT Qp = (INT)CurrentQp;

    if (Settings.IsConstantQp || Settings.Bitrate == 0)
        return;

    /* Pictures of each type cost roughly this much relative to a P picture */
    Normalized = (double)Bits;
    if (Type == AvcPictureIdr)
        Normalized /= 4.0;
    else if (Type == AvcPictureB)
        Normalized *= 2.0;

    CodedFrames++;
    AverageBits = (CodedFrames == 1) ? Normalized : AverageBits * 0.75 + Normalized * 0.25;

    /* The starting QP holds while the first lookahead window drains */
    if (CodedFrames <= Settings.Lookahead + 1)
        return;

    Target = (double)Settings.Bitrate * Settings.FrameRateDen / Settings.FrameRateNum;
    Ratio = AverageBits / Target;
    if (Ratio > 2.0)
        Qp += 2;
    else if (Ratio > 1.15)
        Qp += 1;
    else if (Ratio < 0.4)
        Qp -= 2;
    else if (Ratio < 0.7)
        Qp -= 1;

    if (Qp < (INT)Settings.MinQp)
        Qp = (INT)Settings.MinQp;
    if (Qp > (INT)Settings.MaxQp)
        Qp = (INT)Settings.MaxQp;
    if (Qp < 1)
        Qp = 1;
    if (Qp > 51)
        Qp = 51;
    CurrentQp = (UINT)Qp;
}

VOID
AvcEncoder::EncodePicture(
    _In_ QUEUED_FRAME& Frame,
    _In_ AVC_PICTURE_TYPE Type,
    _In_ UINT DisplayIndex,
    _Inout_ std::deque<AVC_SAMPLE>& Out)
{
    static const UINT8 PrimaryPictureTypes[3] = { 0, 1, 2 };
    std::unique_ptr<AvcPicture> Recon;
    PICTURE_CONTEXT Picture;
    AvcBitWriter Bits;
    AVC_SAMPLE Sample;
    UINT TotalMbs;
    UINT MbsPerSlice;
    UINT SliceIndex;
    UINT FirstMb;
    SIZE_T StartBits;
    LONGLONG Shift = 0;

    if (Scratch != nullptr)
        Recon = std::move(Scratch);
    else
        Recon = std::make_unique<AvcPicture>();
    if (Recon->Width != WidthInMbs * 16 || Recon->Height != HeightInMbs * 16)
        Recon->Allocate(WidthInMbs, HeightInMbs);

    if (Type == AvcPictureIdr)
    {
        if (!NeedIdr)
            IdrPicId = (IdrPicId + 1) % 2;
        FrameNum = 0;
        LastRefFrameNum = 0;
        NeedIdr = FALSE;
    }
    else
    {
        FrameNum = (LastRefFrameNum + 1) % 256;
    }

    Picture.Type = Type;
    Picture.Source = Frame.Source.get();
    Picture.Recon = Recon.get();
    Picture.RefL0 = (Type == AvcPictureB) ? Anchors[0].get() : Anchors[1].get();
    Picture.RefL1 = Anchors[1].get();
    Picture.Colocated = &AnchorMotion[1];
    Picture.Qp = ChooseQp(Type);
    Picture.ChromaQp = AvcChromaQp(Picture.Qp);
    Picture.Lambda = (INT)(0.92 * pow(2.0, ((INT)Picture.Qp - 12) / 6.0) + 0.5);
    if (Picture.Lambda < 1)
        Picture.Lambda = 1;

    /* Access unit delimiter, then the parameter sets on IDR pictures */
    Bits.WriteBits(PrimaryPictureTypes[Type], 3);
    Bits.WriteTrailingBits();
    AvcAppendNal(Sample.Data, 0, 9, Bits.GetBytes());
    if (Type == AvcPictureIdr)
    {
        AvcWriteParameterSets(Settings, Sample.Data);
        if (NeedSei)
        {
            WriteSeiMessages(Sample.Data);
            NeedSei = FALSE;
        }
    }

    /* pic_timing with only pic_struct and two clear clock_timestamp_flags, since there is no HRD */
    if (Settings.IsInterlaced)
    {
        Bits.Reset();
        Bits.WriteBits(1, 8);
        Bits.WriteBits(1, 8);
        Bits.WriteBits(Settings.PicStruct, 4);
        Bits.WriteBits(0, 2);
        Bits.WriteBits(1, 1);
        Bits.WriteBits(0, 1);
        Bits.WriteTrailingBits();
        AvcAppendNal(Sample.Data, 0, 6, Bits.GetBytes());
    }

    for (AVC_MB_INFO& Info : MbInfo)
        Info.Slice = 0;

    StartBits = Sample.Data.size() * 8;
    TotalMbs = WidthInMbs * HeightInMbs;
    MbsPerSlice = (TotalMbs + Settings.SliceCount - 1) / Settings.SliceCount;
    for (SliceIndex = 0, FirstMb = 0; FirstMb < TotalMbs; SliceIndex++, FirstMb += MbsPerSlice)
    {
        UINT LastMb = FirstMb + MbsPerSlice;
        UINT SkipRun = 0;
        UINT Address;

        if (LastMb > TotalMbs)
            LastMb = TotalMbs;

        Picture.Slice = SliceIndex + 1;
        Bits.Reset();
        WriteSliceHeader(Bits, Picture, FirstMb, DisplayIndex % 256);
        for (Address = FirstMb; Address < LastMb; Address++)
            CodeMacroblock(Bits, Picture, Address % WidthInMbs, Address / WidthInMbs, &SkipRun);

        if (SkipRun != 0)
            Bits.WriteUe(SkipRun);
        Bits.WriteTrailingBits();
        AvcAppendNal(Sample.Data, Type == AvcPictureB ? 0 : 3, Type == AvcPictureIdr ? 5 : 1, Bits.GetBytes());
    }

    if (Type != AvcPictureB)
    {
        AvcDeblockPicture(Recon.get(), MbInfo, WidthInMbs, HeightInMbs, !Settings.HasDeblockingControl);
        Recon->ExtendBorders();
        Recon->BuildHalfSamples();
        LastRefFrameNum = FrameNum;
        Scratch = std::move(Anchors[0]);
        Anchors[0] = std::move(Anchors[1]);
        Anchors[1] = std::move(Recon);
        AnchorMotion[0].swap(AnchorMotion[1]);
        AnchorMotion[1] = MbInfo;
    }
    else
    {
        Scratch = std::move(Recon);
    }

    /* With B pictures the presentation times move one frame later so none precedes its decode time */
    if (Settings.HasReordering)
        Shift = (LONGLONG)(10000000ull * Settings.FrameRateDen / Settings.FrameRateNum);

    Sample.Time = Frame.Time + Shift;
    Sample.Duration = Frame.Duration;
    Sample.DecodeTime = DecodeTimes.empty() ? Frame.Time : DecodeTimes.front();
    if (!DecodeTimes.empty())
        DecodeTimes.pop_front();
    Sample.Type = Type;
    Sample.Qp = Picture.Qp;

    UpdateRateControl(Type, Sample.Data.size() * 8 - StartBits);
    Out.push_back(std::move(Sample));
}
