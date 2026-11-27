/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software H.264 decoder: pictures, reference management and the slice loop
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "swh264.hpp"

#include "bitreader.hpp"
#include "trace.hpp"

/* Pictures kept for reuse once nothing else holds them */
constexpr SIZE_T SwPoolLimit = 24;

HRESULT
SwPicture::Allocate(
    _In_ UINT NewMbWidth,
    _In_ UINT NewMbHeight)
{
    UINT Component;
    INT Padding;
    UINT PlaneWidth;
    UINT PlaneHeight;

    MbWidth = NewMbWidth;
    MbHeight = NewMbHeight;
    Width = NewMbWidth * 16;
    Height = NewMbHeight * 16;

    for (Component = 0; Component < 3; Component++)
    {
        Padding = (Component == 0) ? SwLumaPadding : SwChromaPadding;
        PlaneWidth = (Component == 0) ? Width : Width / 2;
        PlaneHeight = (Component == 0) ? Height : Height / 2;
        Stride[Component] = (INT)PlaneWidth + 2 * Padding;
        Storage[Component].assign((SIZE_T)Stride[Component] * (PlaneHeight + 2 * Padding) + 16, 0);
        Plane[Component] = Storage[Component].data() + (SSIZE_T)Padding * Stride[Component] + Padding;
    }

    Motion.assign((SIZE_T)MbWidth * MbHeight * 16, SwMotion());
    MbIntra.assign((SIZE_T)MbWidth * MbHeight, 1);
    return S_OK;
}

VOID
SwPicture::ExtendEdges(VOID)
{
    UINT Component;
    INT Padding;
    INT PlaneWidth;
    INT PlaneHeight;
    INT Row;
    UINT8* Line;

    for (Component = 0; Component < 3; Component++)
    {
        Padding = (Component == 0) ? SwLumaPadding : SwChromaPadding;
        PlaneWidth = (INT)((Component == 0) ? Width : Width / 2);
        PlaneHeight = (INT)((Component == 0) ? Height : Height / 2);

        for (Row = 0; Row < PlaneHeight; Row++)
        {
            Line = Plane[Component] + (SSIZE_T)Row * Stride[Component];
            memset(Line - Padding, Line[0], Padding);
            memset(Line + PlaneWidth, Line[PlaneWidth - 1], Padding);
        }

        for (Row = 1; Row <= Padding; Row++)
        {
            memcpy(Plane[Component] - (SSIZE_T)Row * Stride[Component] - Padding, Plane[Component] - Padding, Stride[Component]);
            memcpy(Plane[Component] + (SSIZE_T)(PlaneHeight - 1 + Row) * Stride[Component] - Padding,
                   Plane[Component] + (SSIZE_T)(PlaneHeight - 1) * Stride[Component] - Padding, Stride[Component]);
        }
    }
}

HRESULT
SwH264Decoder::Configure(
    _In_ const H264Sps& Sps)
{
    if (Sps.ChromaFormatIdc != 1 || Sps.BitDepthLumaMinus8 != 0 || Sps.BitDepthChromaMinus8 != 0 || !Sps.FrameMbsOnly ||
        Sps.QpPrimeYZeroTransformBypass)
    {
        RX_TRACE(L"software decoding needs progressive 8 bit 4:2:0 H.264 (chroma %u, %u bit, frame_mbs_only %u)",
                          Sps.ChromaFormatIdc, Sps.BitDepthLumaMinus8 + 8, Sps.FrameMbsOnly);
        return E_NOTIMPL;
    }

    ActiveSps = Sps;
    WidthInMbs = Sps.WidthInMbs;
    HeightInMbs = Sps.HeightInMbs;
    WidthIn4x4 = WidthInMbs * 4;
    Mbs.assign((SIZE_T)WidthInMbs * HeightInMbs, SwMacroblock());
    Pool.clear();
    IsActive = TRUE;
    return S_OK;
}

SwPictureRef
SwH264Decoder::NewPicture(VOID)
{
    SwPictureRef Picture;

    for (const SwPictureRef& Entry : Pool)
    {
        if (Entry.use_count() == 1 && Entry->MbWidth == WidthInMbs && Entry->MbHeight == HeightInMbs)
        {
            Picture = Entry;
            break;
        }
    }

    if (Picture == nullptr)
    {
        Picture = std::make_shared<SwPicture>();
        if (FAILED(Picture->Allocate(WidthInMbs, HeightInMbs)))
            return nullptr;
        if (Pool.size() < SwPoolLimit)
            Pool.push_back(Picture);
    }

    Picture->Id = NextPictureId++;
    Picture->TopPoc = 0;
    Picture->BottomPoc = 0;
    Picture->Poc = 0;
    Picture->FrameNum = 0;
    Picture->FrameNumWrap = 0;
    Picture->LongTermFrameIdx = 0;
    Picture->IsShortTerm = FALSE;
    Picture->IsLongTerm = FALSE;
    Picture->IsNonExisting = FALSE;
    Picture->NeedsOutput = FALSE;
    Picture->PresentationTime = NvdNoTimestamp;
    return Picture;
}

VOID
SwH264Decoder::ComputePoc(
    _In_ const H264SliceHeader& Slice,
    _Inout_ SwPicture& Picture)
{
    const H264Sps& Sps = ActiveSps;
    BOOLEAN IsIdr = (Slice.NalType == H264NalSliceIdr);
    UINT32 MaxPocLsb = 1u << (Sps.Log2MaxPicOrderCntLsbMinus4 + 4);
    INT64 ExpectedDeltaPerCycle = 0;
    INT64 ExpectedPoc = 0;
    UINT32 AbsFrameNum;
    UINT32 CycleCount;
    UINT32 InCycle;
    INT32 PocMsb;
    UINT32 Index;

    if (IsIdr)
        FrameNumOffset = 0;
    else if (PrevFrameNum > Slice.FrameNum)
        FrameNumOffset = (PrevHadMmco5 ? 0 : PrevFrameNumOffset) + Sps.MaxFrameNum;
    else
        FrameNumOffset = PrevHadMmco5 ? 0 : PrevFrameNumOffset;

    switch (Sps.PicOrderCntType)
    {
        case 0:
            if (IsIdr)
            {
                PrevPocMsb = 0;
                PrevPocLsb = 0;
            }

            if ((INT32)Slice.PicOrderCntLsb < PrevPocLsb && PrevPocLsb - (INT32)Slice.PicOrderCntLsb >= (INT32)(MaxPocLsb / 2))
                PocMsb = PrevPocMsb + (INT32)MaxPocLsb;
            else if ((INT32)Slice.PicOrderCntLsb > PrevPocLsb && (INT32)Slice.PicOrderCntLsb - PrevPocLsb > (INT32)(MaxPocLsb / 2))
                PocMsb = PrevPocMsb - (INT32)MaxPocLsb;
            else
                PocMsb = PrevPocMsb;

            Picture.TopPoc = PocMsb + (INT32)Slice.PicOrderCntLsb;
            Picture.BottomPoc = Picture.TopPoc + Slice.DeltaPicOrderCntBottom;
            if (Slice.NalRefIdc != 0)
            {
                PrevPocMsb = PocMsb;
                PrevPocLsb = (INT32)Slice.PicOrderCntLsb;
            }
            break;

        case 1:
            AbsFrameNum = (Sps.NumRefFramesInPicOrderCntCycle != 0) ? FrameNumOffset + Slice.FrameNum : 0;
            if (Slice.NalRefIdc == 0 && AbsFrameNum > 0)
                AbsFrameNum--;

            for (Index = 0; Index < Sps.NumRefFramesInPicOrderCntCycle; Index++)
                ExpectedDeltaPerCycle += Sps.OffsetForRefFrame[Index];

            if (AbsFrameNum > 0)
            {
                CycleCount = (AbsFrameNum - 1) / Sps.NumRefFramesInPicOrderCntCycle;
                InCycle = (AbsFrameNum - 1) % Sps.NumRefFramesInPicOrderCntCycle;
                ExpectedPoc = (INT64)CycleCount * ExpectedDeltaPerCycle;
                for (Index = 0; Index <= InCycle; Index++)
                    ExpectedPoc += Sps.OffsetForRefFrame[Index];
            }

            if (Slice.NalRefIdc == 0)
                ExpectedPoc += Sps.OffsetForNonRefPic;

            Picture.TopPoc = (INT32)ExpectedPoc + Slice.DeltaPicOrderCnt[0];
            Picture.BottomPoc = Picture.TopPoc + Sps.OffsetForTopToBottomField + Slice.DeltaPicOrderCnt[1];
            break;

        default:
            if (IsIdr)
                Picture.TopPoc = 0;
            else if (Slice.NalRefIdc == 0)
                Picture.TopPoc = 2 * (INT32)(FrameNumOffset + Slice.FrameNum) - 1;
            else
                Picture.TopPoc = 2 * (INT32)(FrameNumOffset + Slice.FrameNum);
            Picture.BottomPoc = Picture.TopPoc;
            break;
    }

    Picture.Poc = std::min(Picture.TopPoc, Picture.BottomPoc);
    PrevFrameNumOffset = FrameNumOffset;
    PrevFrameNum = Slice.FrameNum;
}

VOID
SwH264Decoder::UpdateFrameNumWrap(
    _In_ UINT32 CurrentFrameNum)
{
    for (const SwPictureRef& Entry : Dpb)
    {
        if (!Entry->IsShortTerm)
            continue;

        if (Entry->FrameNum > CurrentFrameNum)
            Entry->FrameNumWrap = (INT32)Entry->FrameNum - (INT32)ActiveSps.MaxFrameNum;
        else
            Entry->FrameNumWrap = (INT32)Entry->FrameNum;
    }
}

VOID
SwH264Decoder::ApplySlidingWindow(VOID)
{
    SwPicture* Oldest = nullptr;
    UINT32 References = 0;

    for (const SwPictureRef& Entry : Dpb)
    {
        if (Entry->IsShortTerm || Entry->IsLongTerm)
            References++;
        if (Entry->IsShortTerm && (Oldest == nullptr || Entry->FrameNumWrap < Oldest->FrameNumWrap))
            Oldest = Entry.get();
    }

    if (References >= std::max<UINT32>(ActiveSps.MaxNumRefFrames, 1) && Oldest != nullptr)
        Oldest->IsShortTerm = FALSE;
}

VOID
SwH264Decoder::FillFrameNumGap(
    _In_ const H264SliceHeader& Slice)
{
    SwPictureRef Filler;
    UINT32 Missing;
    UINT Plane;

    if (Slice.NalType == H264NalSliceIdr || !HasSeenIdr)
        return;
    if (Slice.FrameNum == PrevRefFrameNum || Slice.FrameNum == (PrevRefFrameNum + 1) % ActiveSps.MaxFrameNum)
        return;
    if (!ActiveSps.GapsInFrameNumAllowed)
        return;

    /* 8.2.5.2: each skipped frame_num becomes a non-existing short-term reference, here a gray frame */
    for (Missing = (PrevRefFrameNum + 1) % ActiveSps.MaxFrameNum; Missing != Slice.FrameNum;
         Missing = (Missing + 1) % ActiveSps.MaxFrameNum)
    {
        UpdateFrameNumWrap(Missing);
        ApplySlidingWindow();
        PruneDpb();

        Filler = NewPicture();
        if (Filler == nullptr)
            return;
        for (Plane = 0; Plane < 3; Plane++)
            memset(Filler->Storage[Plane].data(), 128, Filler->Storage[Plane].size());
        std::fill(Filler->MbIntra.begin(), Filler->MbIntra.end(), (UINT8)1);
        Filler->FrameNum = Missing;
        Filler->IsShortTerm = TRUE;
        Filler->IsNonExisting = TRUE;
        Dpb.push_back(Filler);
        PrevRefFrameNum = Missing;
    }
}

VOID
SwH264Decoder::MarkCurrent(
    _In_ const H264SliceHeader& Slice,
    _Inout_ SwPicture& Picture,
    _Out_ BOOLEAN* HadMmco5)
{
    BOOLEAN IsLongTermCurrent = FALSE;
    INT32 PicNumX;
    INT32 Temp;

    *HadMmco5 = FALSE;
    if (Slice.NalRefIdc == 0)
        return;

    UpdateFrameNumWrap(Slice.FrameNum);

    if (Slice.NalType == H264NalSliceIdr)
    {
        for (const SwPictureRef& Entry : Dpb)
        {
            Entry->IsShortTerm = FALSE;
            Entry->IsLongTerm = FALSE;
        }

        IsLongTermCurrent = Slice.LongTermReference;
        Picture.LongTermFrameIdx = 0;
        MaxLongTermFrameIdx = Slice.LongTermReference ? 0 : -1;
    }
    else if (!Slice.AdaptiveRefPicMarking)
    {
        ApplySlidingWindow();
    }
    else
    {
        /* 8.2.5.4 for frames */
        for (const H264Mmco& Mmco : Slice.Mmcos)
        {
            PicNumX = (INT32)Slice.FrameNum - (INT32)(Mmco.DifferenceOfPicNumsMinus1 + 1);

            switch (Mmco.Operation)
            {
                case H264MmcoForgetShort:
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsShortTerm && Entry->FrameNumWrap == PicNumX)
                            Entry->IsShortTerm = FALSE;
                    }
                    break;

                case H264MmcoForgetLong:
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsLongTerm && Entry->LongTermFrameIdx == Mmco.LongTermPicNum)
                            Entry->IsLongTerm = FALSE;
                    }
                    break;

                case H264MmcoShortToLong:
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsLongTerm && Entry->LongTermFrameIdx == Mmco.LongTermFrameIdx)
                            Entry->IsLongTerm = FALSE;
                    }
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsShortTerm && Entry->FrameNumWrap == PicNumX)
                        {
                            Entry->IsShortTerm = FALSE;
                            Entry->IsLongTerm = TRUE;
                            Entry->LongTermFrameIdx = Mmco.LongTermFrameIdx;
                        }
                    }
                    break;

                case H264MmcoSetMaxLongIndex:
                    MaxLongTermFrameIdx = (INT32)Mmco.MaxLongTermFrameIdxPlus1 - 1;
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsLongTerm && (INT32)Entry->LongTermFrameIdx > MaxLongTermFrameIdx)
                            Entry->IsLongTerm = FALSE;
                    }
                    break;

                case H264MmcoForgetAll:
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        Entry->IsShortTerm = FALSE;
                        Entry->IsLongTerm = FALSE;
                    }
                    MaxLongTermFrameIdx = -1;
                    *HadMmco5 = TRUE;
                    break;

                case H264MmcoCurrentToLong:
                    for (const SwPictureRef& Entry : Dpb)
                    {
                        if (Entry->IsLongTerm && Entry->LongTermFrameIdx == Mmco.LongTermFrameIdx)
                            Entry->IsLongTerm = FALSE;
                    }
                    IsLongTermCurrent = TRUE;
                    Picture.LongTermFrameIdx = Mmco.LongTermFrameIdx;
                    break;

                default:
                    break;
            }
        }
    }

    Picture.IsLongTerm = IsLongTermCurrent;
    Picture.IsShortTerm = !IsLongTermCurrent;

    if (*HadMmco5)
    {
        /* The picture now counts as frame_num 0 with its POC rebased to zero */
        Temp = std::min(Picture.TopPoc, Picture.BottomPoc);
        Picture.TopPoc -= Temp;
        Picture.BottomPoc -= Temp;
        Picture.Poc = 0;
        Picture.FrameNum = 0;
        PrevPocMsb = 0;
        PrevPocLsb = Picture.TopPoc;
        PrevFrameNum = 0;
    }
}

VOID
SwH264Decoder::PruneDpb(VOID)
{
    SIZE_T Index = 0;

    while (Index < Dpb.size())
    {
        if (Dpb[Index]->IsShortTerm || Dpb[Index]->IsLongTerm || Dpb[Index]->NeedsOutput)
            Index++;
        else
            Dpb.erase(Dpb.begin() + Index);
    }
}

VOID
SwH264Decoder::OutputOne(
    _Inout_ std::vector<SwOutputFrame>& Ready)
{
    SwPicture* Next = nullptr;
    SwPictureRef Chosen;

    for (const SwPictureRef& Entry : Dpb)
    {
        if (Entry->NeedsOutput && (Next == nullptr || Entry->Poc < Next->Poc))
        {
            Next = Entry.get();
            Chosen = Entry;
        }
    }

    if (Next == nullptr)
        return;

    Ready.push_back({ Chosen, Chosen->PresentationTime });
    Next->NeedsOutput = FALSE;
    PruneDpb();
}

static
BOOLEAN
SwHasWaiting(
    _In_ const std::vector<SwPictureRef>& Dpb)
{
    for (const SwPictureRef& Entry : Dpb)
    {
        if (Entry->NeedsOutput)
            return TRUE;
    }

    return FALSE;
}

/* Orderings of 8.2.4.2.1 and 8.2.4.2.3 */
static
bool
SwByLongTermIndex(
    _In_ const SwPicture* First,
    _In_ const SwPicture* Second)
{
    return First->LongTermFrameIdx < Second->LongTermFrameIdx;
}

static
bool
SwByPicNumDescending(
    _In_ const SwPicture* First,
    _In_ const SwPicture* Second)
{
    return First->FrameNumWrap > Second->FrameNumWrap;
}

static
bool
SwByPocDescending(
    _In_ const SwPicture* First,
    _In_ const SwPicture* Second)
{
    return First->Poc > Second->Poc;
}

static
bool
SwByPocAscending(
    _In_ const SwPicture* First,
    _In_ const SwPicture* Second)
{
    return First->Poc < Second->Poc;
}

/* 8.2.4.2: initial lists of a frame, then 8.2.4.3 modifications */
BOOLEAN
SwH264Decoder::BuildReferenceLists(
    _In_ const H264SliceHeader& Slice)
{
    std::vector<SwPicture*> ShortTerm;
    std::vector<SwPicture*> LongTerm;
    std::vector<SwPicture*> Initial[2];
    INT32 MaxPicNum = (INT32)ActiveSps.MaxFrameNum;
    INT32 CurrPicNum = (INT32)Slice.FrameNum;
    INT32 PicNumPred;
    INT32 PicNumNoWrap;
    INT32 PicNum;
    UINT List;
    UINT Index;
    UINT Count;
    UINT RefIdx;
    UINT Next;
    INT Insert;

    for (List = 0; List < 2; List++)
    {
        RefCount[List] = 0;
        for (Index = 0; Index < 33; Index++)
            RefList[List][Index].reset();
    }

    if (SliceType == H264SliceI)
        return TRUE;

    UpdateFrameNumWrap(Slice.FrameNum);
    for (const SwPictureRef& Entry : Dpb)
    {
        if (Entry->IsShortTerm)
            ShortTerm.push_back(Entry.get());
        else if (Entry->IsLongTerm)
            LongTerm.push_back(Entry.get());
    }

    std::sort(LongTerm.begin(), LongTerm.end(), SwByLongTermIndex);

    if (SliceType == H264SliceP)
    {
        std::sort(ShortTerm.begin(), ShortTerm.end(), SwByPicNumDescending);
        Initial[0] = ShortTerm;
        Initial[0].insert(Initial[0].end(), LongTerm.begin(), LongTerm.end());
    }
    else
    {
        INT32 Poc = Current->Poc;
        std::vector<SwPicture*> Before;
        std::vector<SwPicture*> After;

        for (SwPicture* Entry : ShortTerm)
        {
            if (Entry->Poc < Poc)
                Before.push_back(Entry);
            else
                After.push_back(Entry);
        }

        std::sort(Before.begin(), Before.end(), SwByPocDescending);
        std::sort(After.begin(), After.end(), SwByPocAscending);

        Initial[0] = Before;
        Initial[0].insert(Initial[0].end(), After.begin(), After.end());
        Initial[0].insert(Initial[0].end(), LongTerm.begin(), LongTerm.end());
        Initial[1] = After;
        Initial[1].insert(Initial[1].end(), Before.begin(), Before.end());
        Initial[1].insert(Initial[1].end(), LongTerm.begin(), LongTerm.end());

        if (Initial[1].size() > 1 && Initial[0] == Initial[1])
            std::swap(Initial[1][0], Initial[1][1]);
    }

    for (List = 0; List < (SliceType == H264SliceB ? 2u : 1u); List++)
    {
        Count = Slice.NumRefIdxActive[List];
        RefCount[List] = Count;

        for (Index = 0; Index < Count && Index < Initial[List].size(); Index++)
        {
            for (const SwPictureRef& Entry : Dpb)
            {
                if (Entry.get() == Initial[List][Index])
                    RefList[List][Index] = Entry;
            }
        }

        /* 8.2.4.3.1 and 8.2.4.3.2 */
        PicNumPred = CurrPicNum;
        RefIdx = 0;
        for (Index = 0; Index < Slice.ModificationCount[List]; Index++)
        {
            const H264RefModification& Operation = Slice.Modifications[List][Index];
            SwPictureRef Picture;

            if (Operation.Idc < 2)
            {
                if (Operation.Idc == 0)
                {
                    PicNumNoWrap = PicNumPred - (INT32)(Operation.Value + 1);
                    if (PicNumNoWrap < 0)
                        PicNumNoWrap += MaxPicNum;
                }
                else
                {
                    PicNumNoWrap = PicNumPred + (INT32)(Operation.Value + 1);
                    if (PicNumNoWrap >= MaxPicNum)
                        PicNumNoWrap -= MaxPicNum;
                }

                PicNumPred = PicNumNoWrap;
                PicNum = (PicNumNoWrap > CurrPicNum) ? PicNumNoWrap - MaxPicNum : PicNumNoWrap;
                for (const SwPictureRef& Entry : Dpb)
                {
                    if (Entry->IsShortTerm && Entry->FrameNumWrap == PicNum)
                        Picture = Entry;
                }
            }
            else if (Operation.Idc == 2)
            {
                for (const SwPictureRef& Entry : Dpb)
                {
                    if (Entry->IsLongTerm && Entry->LongTermFrameIdx == Operation.Value)
                        Picture = Entry;
                }
            }
            else
            {
                continue;
            }

            if (Picture == nullptr || RefIdx >= Count)
                return FALSE;

            /* Shift the list down, put the picture in, and drop its later duplicate */
            for (Insert = (INT)Count; Insert > (INT)RefIdx; Insert--)
                RefList[List][Insert] = RefList[List][Insert - 1];
            RefList[List][RefIdx++] = Picture;
            Next = RefIdx;
            for (Insert = (INT)RefIdx; Insert <= (INT)Count; Insert++)
            {
                if (RefList[List][Insert] != Picture)
                    RefList[List][Next++] = RefList[List][Insert];
            }
            for (; Next <= Count; Next++)
                RefList[List][Next].reset();
        }

        RefList[List][Count].reset();
    }

    return TRUE;
}

/* 8.4.2.3.1: implicit weights for every pair of references */
VOID
SwH264Decoder::PrepareWeights(
    _In_ const H264SliceHeader& Slice)
{
    const SwPicture* Picture0;
    const SwPicture* Picture1;
    UINT Index0;
    UINT Index1;
    INT Tb;
    INT Td;
    INT Tx;
    INT Scale;
    INT Weight;

    if (SliceType != H264SliceB || ActivePps.WeightedBipredIdc != 2)
        return;

    for (Index0 = 0; Index0 < RefCount[0]; Index0++)
    {
        for (Index1 = 0; Index1 < RefCount[1]; Index1++)
        {
            Picture0 = RefList[0][Index0].get();
            Picture1 = RefList[1][Index1].get();
            Weight = 32;
            if (Picture0 != nullptr && Picture1 != nullptr && Picture1->Poc != Picture0->Poc && !Picture0->IsLongTerm &&
                !Picture1->IsLongTerm)
            {
                Tb = SwClip3(-128, 127, Current->Poc - Picture0->Poc);
                Td = SwClip3(-128, 127, Picture1->Poc - Picture0->Poc);
                Tx = (16384 + abs(Td / 2)) / Td;
                Scale = SwClip3(-1024, 1023, (Tb * Tx + 32) >> 6);
                if ((Scale >> 2) >= -64 && (Scale >> 2) <= 128)
                    Weight = Scale >> 2;
            }

            ImplicitWeight[Index0][Index1] = (INT16)Weight;
        }
    }

    UNREFERENCED_PARAMETER(Slice);
}

VOID
SwH264Decoder::SetupMacroblock(
    _In_ UINT Addr)
{
    UINT Index;

    MbAddr = Addr;
    MbX = Addr % WidthInMbs;
    MbY = Addr / WidthInMbs;
    Mb = &Mbs[Addr];

    memset(Mb, 0, sizeof(*Mb));
    Mb->SliceNum = SliceNum;
    Mb->QpY = (INT8)QpY;
    Mb->QpDeblock = (INT8)QpY;
    for (Index = 0; Index < 16; Index++)
        Mb->IntraModes[Index] = -1;

    DecodedMask = 0;
    Current->MbIntra[Addr] = 0;
    for (Index = 0; Index < 16; Index++)
    {
        SwMotion& Entry = MotionAt(Index & 3, Index >> 2);

        Entry.RefIdx[0] = Entry.RefIdx[1] = -1;
        Entry.RefPicId[0] = Entry.RefPicId[1] = -1;
        Entry.Mv[0][0] = Entry.Mv[0][1] = Entry.Mv[1][0] = Entry.Mv[1][1] = 0;
    }
}

BOOLEAN
SwH264Decoder::ReadSkipFlag(VOID)
{
    UINT Blk;
    INT Left = NeighborMb(-1, 0, &Blk);
    INT Top = NeighborMb(0, -1, &Blk);
    UINT Increment = ((Left >= 0 && !Mbs[Left].SkipFlag) ? 1 : 0) + ((Top >= 0 && !Mbs[Top].SkipFlag) ? 1 : 0);

    return Cabac.Decision(((SliceType == H264SliceB) ? 24 : 11) + Increment) != 0;
}

HRESULT
SwH264Decoder::DecodeSlice(
    _In_ const AccessUnit& Unit,
    _In_ const SliceRef& Slice)
{
    const UINT8* Payload = &Unit.Data[Slice.Offset];
    UINT TotalMbs = WidthInMbs * HeightInMbs;
    SwSliceFilter Filter;
    UINT Addr;
    UINT Run;
    BOOLEAN IsMore;

    Header = Slice.Header;
    SliceType = Header.SliceType;
    if (SliceType == H264SliceSp || SliceType == H264SliceSi)
        return E_NOTIMPL;

    Rbsp = NvdUnescapeRbsp(Payload + 1, Slice.Size - 1);
    Rbsp.insert(Rbsp.end(), 16, 0);
    Reader.Initialize(Rbsp.data(), Rbsp.size() - 16, Header.HeaderBits);

    if (SliceNum >= 0x7FFF)
        return E_FAIL;
    SliceNum++;
    Filter.DisableIdc = Header.DisableDeblockingFilterIdc;
    Filter.AlphaOffset = Header.SliceAlphaC0OffsetDiv2;
    Filter.BetaOffset = Header.SliceBetaOffsetDiv2;
    SliceFilters.push_back(Filter);

    if (!BuildReferenceLists(Header))
        return E_FAIL;
    if (SliceType != H264SliceI && RefList[0][0] == nullptr)
        return E_FAIL;
    PrepareWeights(Header);

    QpY = 26 + ActivePps.PicInitQpMinus26 + Header.SliceQpDelta;
    if (QpY < 0 || QpY > 51)
        return E_FAIL;
    LastQpDelta = 0;

    IsCabac = ActivePps.EntropyCodingMode;
    if (IsCabac)
    {
        Reader.AlignToByte();
        Cabac.Start(Reader, SliceType, Header.CabacInitIdc, QpY);
    }

    /* 7.3.4 */
    Addr = Header.FirstMbInSlice;
    if (Addr >= TotalMbs)
        return E_FAIL;
    for (;;)
    {
        IsMore = TRUE;
        if (SliceType != H264SliceI)
        {
            if (!IsCabac)
            {
                Run = Reader.ReadUe();
                if (Run > TotalMbs - Addr)
                    return E_FAIL;
                if (Run > 0)
                {
                    while (Run-- > 0)
                    {
                        SetupMacroblock(Addr++);
                        DecodeSkip();
                    }
                    IsMore = Reader.HasMoreData();
                }
            }
            else
            {
                if (Addr >= TotalMbs)
                    return E_FAIL;
                SetupMacroblock(Addr);
                if (ReadSkipFlag())
                {
                    DecodeSkip();
                    Addr++;
                    IsMore = FALSE;
                }
            }
        }

        if (IsMore)
        {
            if (Addr >= TotalMbs)
                return E_FAIL;
            if (!IsCabac || SliceType == H264SliceI)
                SetupMacroblock(Addr);
            if (!DecodeMacroblock())
            {
                RX_TRACE(L"macroblock %u of slice %d is broken", Addr, SliceNum);
                return E_FAIL;
            }
            Addr++;
        }

        if (IsCabac ? Cabac.Terminate() : !Reader.HasMoreData())
            break;
        if (Reader.IsOverrun())
            return E_FAIL;
    }

    return S_OK;
}

HRESULT
SwH264Decoder::DecodePicture(
    _In_ const AccessUnit& Unit,
    _In_ H264SliceType PictureType,
    _Inout_ std::vector<SwOutputFrame>& Ready)
{
    const H264SliceHeader& First = Slices[0].Header;
    const H264Sps& Sps = SpsTable[PpsTable[First.PpsId].SpsId];
    BOOLEAN IsIdr = (First.NalType == H264NalSliceIdr);
    BOOLEAN HadMmco5;
    UINT32 Waiting;
    HRESULT hr;

    if (First.FieldPic)
        return E_NOTIMPL;

    if (!IsActive || Sps.CodedWidth != ActiveSps.CodedWidth || Sps.CodedHeight != ActiveSps.CodedHeight)
    {
        /* A new picture size starts over: everything before it is shown first */
        while (SwHasWaiting(Dpb))
            OutputOne(Ready);
        Dpb.clear();
        hr = Configure(Sps);
        if (FAILED(hr))
            return hr;
    }
    else
    {
        ActiveSps = Sps;
    }

    if (!HasSeenIdr && !IsIdr)
        return S_FALSE;

    if (IsIdr)
    {
        if (First.NoOutputOfPriorPics)
        {
            for (const SwPictureRef& Entry : Dpb)
                Entry->NeedsOutput = FALSE;
        }
        while (SwHasWaiting(Dpb))
            OutputOne(Ready);

        for (const SwPictureRef& Entry : Dpb)
        {
            Entry->IsShortTerm = FALSE;
            Entry->IsLongTerm = FALSE;
        }
        PruneDpb();

        HasSeenIdr = TRUE;
        PrevRefFrameNum = 0;
        PrevHadMmco5 = FALSE;
    }

    FillFrameNumGap(First);

    Current = NewPicture();
    if (Current == nullptr)
        return E_OUTOFMEMORY;
    Current->FrameNum = First.FrameNum;
    Current->PresentationTime = Unit.PresentationTime;
    ComputePoc(First, *Current);

    ActivePps = PpsTable[First.PpsId];
    PrepareScaling();
    for (SwMacroblock& Entry : Mbs)
        Entry.SliceNum = -1;
    SliceFilters.clear();
    SliceNum = -1;

    for (const SliceRef& Slice : Slices)
    {
        hr = DecodeSlice(Unit, Slice);
        if (FAILED(hr))
        {
            /* A broken slice leaves its macroblocks as they are; the rest of the picture still decodes */
            RX_TRACE(L"slice at macroblock %u failed (0x%08lX)", Slice.Header.FirstMbInSlice, hr);
        }
    }

    DeblockPicture();
    Current->ExtendEdges();

    MarkCurrent(First, *Current, &HadMmco5);
    PruneDpb();

    if (HadMmco5)
    {
        while (SwHasWaiting(Dpb))
            OutputOne(Ready);
    }

    if (First.NalRefIdc != 0)
        PrevRefFrameNum = Current->FrameNum;
    PrevHadMmco5 = HadMmco5;

    Current->NeedsOutput = TRUE;
    Dpb.push_back(Current);
    Current.reset();
    UNREFERENCED_PARAMETER(PictureType);

    for (;;)
    {
        Waiting = 0;
        for (const SwPictureRef& Entry : Dpb)
        {
            if (Entry->NeedsOutput)
                Waiting++;
        }

        if (Waiting == 0)
            break;
        if ((!IsReorderBumping || Waiting <= ActiveSps.ReorderFrames) && Dpb.size() <= ActiveSps.MaxDpbFrames)
            break;

        OutputOne(Ready);
    }

    return S_OK;
}

HRESULT
SwH264Decoder::DecodeAccessUnit(
    _In_ const AccessUnit& Unit,
    _Inout_ std::vector<SwOutputFrame>& Ready)
{
    std::vector<H264NalUnit> Units;
    H264SliceType PictureType = H264SliceI;
    SliceRef Slice;
    H264Sps Sps;
    H264Pps Pps;
    HRESULT hr;

    H264SplitAnnexB(Unit.Data.data(), Unit.Data.size(), Units);
    Slices.clear();

    for (const H264NalUnit& Nal : Units)
    {
        const UINT8* Payload = &Unit.Data[Nal.PayloadOffset];

        if (Nal.PayloadSize < 2)
            continue;

        switch (Nal.Type)
        {
            case H264NalSps:
                if (H264ParseSps(Payload, Nal.PayloadSize, &Sps))
                    SpsTable[Sps.SpsId] = Sps;
                break;

            case H264NalPps:
                if (H264ParsePps(Payload, Nal.PayloadSize, SpsTable.data(), &Pps))
                    PpsTable[Pps.PpsId] = Pps;
                break;

            case H264NalSlice:
            case H264NalSliceIdr:
                if (!H264ParseSliceHeader(Payload, Nal.PayloadSize, SpsTable.data(), PpsTable.data(), &Slice.Header))
                    break;

                /* A slice starting at macroblock 0 opens a new picture */
                if (!Slices.empty() && Slice.Header.FirstMbInSlice == 0)
                {
                    hr = DecodePicture(Unit, PictureType, Ready);
                    if (FAILED(hr))
                        return hr;
                    Slices.clear();
                }

                if (Slices.empty())
                    PictureType = H264SliceI;
                if (Slice.Header.SliceType == H264SliceB)
                    PictureType = H264SliceB;
                else if (Slice.Header.SliceType == H264SliceP && PictureType != H264SliceB)
                    PictureType = H264SliceP;

                Slice.Offset = Nal.PayloadOffset;
                Slice.Size = Nal.PayloadSize;
                Slices.push_back(Slice);
                break;

            default:
                break;
        }
    }

    if (Slices.empty())
        return S_OK;

    hr = DecodePicture(Unit, PictureType, Ready);
    Slices.clear();
    return hr;
}

VOID
SwH264Decoder::Drain(
    _Inout_ std::vector<SwOutputFrame>& Ready)
{
    while (SwHasWaiting(Dpb))
        OutputOne(Ready);
}

VOID
SwH264Decoder::Reset(VOID)
{
    Dpb.clear();
    Current.reset();
    PrevPocMsb = 0;
    PrevPocLsb = 0;
    PrevFrameNum = 0;
    PrevFrameNumOffset = 0;
    PrevRefFrameNum = 0;
    FrameNumOffset = 0;
    PrevHadMmco5 = FALSE;
    MaxLongTermFrameIdx = -1;
    HasSeenIdr = FALSE;
}
