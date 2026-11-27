/*
 * PROJECT:     ReactX Media Foundation video decoders
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software H.264 decoder for when there is no hardware decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

#include <algorithm>
#include <memory>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "h264syntax.hpp"
#include "source.hpp"

/* Samples kept around each plane so motion vectors pointing outside the picture read edge copies */
constexpr INT SwLumaPadding = 48;
constexpr INT SwChromaPadding = 24;

/* Motion of one 4x4 luma block, kept with the picture for direct prediction and deblocking */
struct SwMotion
{
    INT16 Mv[2][2];
    INT8 RefIdx[2];
    INT32 RefPicId[2];
};

/* A decoded frame with its reference marking state */
class SwPicture
{
public:
    HRESULT
    Allocate(
        _In_ UINT MbWidth,
        _In_ UINT MbHeight);

    /* Copies the edge samples into the padding once the picture is final */
    VOID
    ExtendEdges(VOID);

    UINT MbWidth = 0;
    UINT MbHeight = 0;
    UINT Width = 0;
    UINT Height = 0;
    INT Stride[3] = {};
    UINT8* Plane[3] = {};
    std::vector<UINT8> Storage[3];
    std::vector<SwMotion> Motion;
    std::vector<UINT8> MbIntra;

    INT32 Id = 0;
    INT32 TopPoc = 0;
    INT32 BottomPoc = 0;
    INT32 Poc = 0;
    UINT32 FrameNum = 0;
    INT32 FrameNumWrap = 0;
    UINT32 LongTermFrameIdx = 0;
    BOOLEAN IsShortTerm = FALSE;
    BOOLEAN IsLongTerm = FALSE;
    BOOLEAN IsNonExisting = FALSE;
    BOOLEAN NeedsOutput = FALSE;
    INT64 PresentationTime = NvdNoTimestamp;
};

using SwPictureRef = std::shared_ptr<SwPicture>;

struct SwOutputFrame
{
    SwPictureRef Picture;
    INT64 PresentationTime;
};

/* Reads an RBSP with a 64 bit window; the buffer carries eight zero bytes past its end */
class SwBitReader
{
public:
    VOID
    Initialize(
        _In_reads_bytes_(Size) const UINT8* NewData,
        _In_ SIZE_T Size,
        _In_ SIZE_T StartBit)
    {
        Data = NewData;
        SizeInBits = Size * 8;
        StopBit = FindStopBit(NewData, Size);
        Position = StartBit;
    }

    UINT32
    Peek(
        _In_ UINT Count) const
    {
        const UINT8* Bytes;
        UINT64 Window;

        /* Corrupt streams can run past the end; the caller pads sixteen zero bytes */
        if (Count == 0 || Position > SizeInBits + 64)
            return 0;

        Bytes = Data + (Position >> 3);
        Window = ((UINT64)Bytes[0] << 56) | ((UINT64)Bytes[1] << 48) | ((UINT64)Bytes[2] << 40) |
                 ((UINT64)Bytes[3] << 32) | ((UINT64)Bytes[4] << 24) | ((UINT64)Bytes[5] << 16) |
                 ((UINT64)Bytes[6] << 8) | (UINT64)Bytes[7];
        return (UINT32)((Window << (Position & 7)) >> (64 - Count));
    }

    UINT32
    Read(
        _In_ UINT Count)
    {
        UINT32 Value = Peek(Count);

        Position += Count;
        return Value;
    }

    UINT32
    ReadBit(VOID)
    {
        return Read(1);
    }

    VOID
    Skip(
        _In_ UINT Count)
    {
        Position += Count;
    }

    UINT32
    ReadUe(VOID)
    {
        UINT LeadingZeros = 0;

        while (Peek(1) == 0 && LeadingZeros < 32 && Position < SizeInBits)
        {
            LeadingZeros++;
            Position++;
        }

        Position++;
        if (LeadingZeros == 0)
            return 0;
        if (LeadingZeros >= 32)
            return 0xFFFFFFFF;
        return ((1u << LeadingZeros) - 1) + Read(LeadingZeros);
    }

    INT32
    ReadSe(VOID)
    {
        UINT32 Code = ReadUe();

        return (Code & 1) ? (INT32)((Code + 1) / 2) : -(INT32)(Code / 2);
    }

    VOID
    AlignToByte(VOID)
    {
        Position = (Position + 7) & ~(SIZE_T)7;
    }

    /* more_rbsp_data(): payload bits remain before the stop bit */
    BOOLEAN
    HasMoreData(VOID) const
    {
        return Position < StopBit;
    }

    BOOLEAN
    IsOverrun(VOID) const
    {
        return Position > SizeInBits;
    }

    SIZE_T
    GetPosition(VOID) const
    {
        return Position;
    }

private:
    static
    SIZE_T
    FindStopBit(
        _In_reads_bytes_(Size) const UINT8* Bytes,
        _In_ SIZE_T Size)
    {
        SIZE_T Index = Size;
        UINT Bit;

        while (Index > 0 && Bytes[Index - 1] == 0)
            Index--;
        if (Index == 0)
            return 0;

        Bit = 0;
        while (!(Bytes[Index - 1] & (1u << Bit)))
            Bit++;
        return Index * 8 - 1 - Bit;
    }

    const UINT8* Data = nullptr;
    SIZE_T SizeInBits = 0;
    SIZE_T StopBit = 0;
    SIZE_T Position = 0;
};

/* The arithmetic decoding engine and context models of 9.3 */
class SwCabac
{
public:
    VOID
    Start(
        _Inout_ SwBitReader& NewReader,
        _In_ H264SliceType SliceType,
        _In_ UINT CabacInitIdc,
        _In_ INT SliceQp);

    UINT
    Decision(
        _In_ UINT ContextIndex);

    UINT
    Bypass(VOID);

    UINT
    Terminate(VOID);

    /* Starts the engine again on the bits after the I_PCM samples */
    VOID
    Restart(VOID);

private:
    VOID
    Renormalize(VOID);

    SwBitReader* Reader = nullptr;
    UINT32 Range = 0;
    UINT32 Offset = 0;
    UINT8 State[460] = {};
};

/* Persistent state of one macroblock of the picture being decoded */
struct SwMacroblock
{
    INT16 SliceNum;
    UINT8 Kind;
    UINT8 Transform8x8;
    UINT8 CbpLuma;
    UINT8 CbpChroma;
    INT8 QpY;
    INT8 QpDeblock;
    UINT8 ChromaPredMode;
    UINT8 SkipFlag;
    UINT8 DirectMask;
    INT8 IntraModes[16];
    UINT8 TotalCoeff[24];
    UINT32 CodedFlags;
    UINT16 NonZero;
    UINT8 MvdAbs[2][16][2];
};

enum SwMbKind : UINT8
{
    SwMbIntra4x4,
    SwMbIntra8x8,
    SwMbIntra16x16,
    SwMbIntraPcm,
    SwMbPSkip,
    SwMbBSkip,
    SwMbBDirect16x16,
    SwMbInter,
};

inline
BOOLEAN
SwIsIntra(
    _In_ UINT8 Kind)
{
    return Kind <= SwMbIntraPcm;
}

/* Bits of SwMacroblock::CodedFlags past the 16 luma blocks */
constexpr UINT32 SwCodedChromaAc = 16;
constexpr UINT32 SwCodedLumaDc = 1u << 24;
constexpr UINT32 SwCodedChromaDc = 1u << 25;

/* Deblocking parameters of a slice, looked up by the slice number of a macroblock */
struct SwSliceFilter
{
    UINT8 DisableIdc;
    INT8 AlphaOffset;
    INT8 BetaOffset;
};

/* Coefficients of one macroblock in raster order inside each block, before scaling */
struct SwResidual
{
    INT16 Luma[16][16];
    INT16 Luma8x8[4][64];
    INT16 LumaDc[16];
    INT16 Chroma[2][4][16];
    INT16 ChromaDc[2][4];
};

/* Neighboring samples of an intra block: Top[0] is p[-1,-1], Top[1 + x] is p[x,-1], Left[y] is p[-1,y] */
struct SW_INTRA_EDGE
{
    UINT8 Top[33];
    UINT8 Left[16];
    BOOLEAN HasTop;
    BOOLEAN HasLeft;
    BOOLEAN HasCorner;
    BOOLEAN HasTopRight;
};

class SwH264Decoder
{
public:
    HRESULT
    DecodeAccessUnit(
        _In_ const AccessUnit& Unit,
        _Inout_ std::vector<SwOutputFrame>& Ready);

    VOID
    Drain(
        _Inout_ std::vector<SwOutputFrame>& Ready);

    VOID
    Reset(VOID);

    BOOLEAN
    IsConfigured(VOID) const
    {
        return IsActive;
    }

    const H264Sps&
    GetActiveSps(VOID) const
    {
        return ActiveSps;
    }

    VOID
    SetReorderBumping(
        _In_ BOOLEAN Enable)
    {
        IsReorderBumping = Enable;
    }

private:
    struct SliceRef
    {
        SIZE_T Offset;
        SIZE_T Size;
        H264SliceHeader Header;
    };

    /* swh264.cpp: pictures, references and the slice loop */
    HRESULT
    Configure(
        _In_ const H264Sps& Sps);

    HRESULT
    DecodePicture(
        _In_ const AccessUnit& Unit,
        _In_ H264SliceType PictureType,
        _Inout_ std::vector<SwOutputFrame>& Ready);

    VOID
    ComputePoc(
        _In_ const H264SliceHeader& Slice,
        _Inout_ SwPicture& Picture);

    VOID
    FillFrameNumGap(
        _In_ const H264SliceHeader& Slice);

    VOID
    MarkCurrent(
        _In_ const H264SliceHeader& Slice,
        _Inout_ SwPicture& Picture,
        _Out_ BOOLEAN* HadMmco5);

    VOID
    UpdateFrameNumWrap(
        _In_ UINT32 CurrentFrameNum);

    VOID
    ApplySlidingWindow(VOID);

    VOID
    OutputOne(
        _Inout_ std::vector<SwOutputFrame>& Ready);

    VOID
    PruneDpb(VOID);

    SwPictureRef
    NewPicture(VOID);

    BOOLEAN
    BuildReferenceLists(
        _In_ const H264SliceHeader& Slice);

    VOID
    PrepareWeights(
        _In_ const H264SliceHeader& Slice);

    HRESULT
    DecodeSlice(
        _In_ const AccessUnit& Unit,
        _In_ const SliceRef& Slice);

    VOID
    SetupMacroblock(
        _In_ UINT Addr);

    BOOLEAN
    ReadSkipFlag(VOID);

    /* swh264mb.cpp: macroblock syntax */
    INT
    NeighborMb(
        _In_ INT X4,
        _In_ INT Y4,
        _Out_ UINT* BlkIdx) const;

    BOOLEAN
    IsMbAvailable(
        _In_ INT Addr) const
    {
        return Addr >= 0 && Mbs[Addr].SliceNum == SliceNum;
    }

    BOOLEAN
    DecodeMacroblock(VOID);

    BOOLEAN
    DecodeSkip(VOID);

    UINT
    ReadMbType(VOID);

    BOOLEAN
    ReadIntraModes(
        _In_ BOOLEAN Is8x8);

    BOOLEAN
    ReadInterPrediction(
        _In_ UINT MbType);

    BOOLEAN
    ReadSubMbPrediction(
        _In_ UINT MbType);

    INT
    ReadRefIdx(
        _In_ UINT List,
        _In_ UINT X4,
        _In_ UINT Y4);

    INT
    ReadMvd(
        _In_ UINT List,
        _In_ UINT Component,
        _In_ UINT X4,
        _In_ UINT Y4);

    UINT
    ReadCodedBlockPattern(VOID);

    BOOLEAN
    ReadTransform8x8Flag(VOID);

    INT
    ReadQpDelta(VOID);

    BOOLEAN
    ReadResidual(VOID);

    BOOLEAN
    ReadPcm(VOID);

    INT
    ReadBlock(
        _Out_writes_(MaxCoeff) INT16* Levels,
        _In_ UINT MaxCoeff,
        _In_ UINT Category,
        _In_ UINT Index);

    INT
    CavlcLumaNc(
        _In_ UINT BlkIdx) const;

    INT
    CavlcChromaNc(
        _In_ UINT Plane,
        _In_ UINT BlkIdx) const;

    UINT
    CabacCodedFlagContext(
        _In_ UINT Category,
        _In_ UINT Index) const;

    VOID
    StoreMotion(
        _In_ UINT X4,
        _In_ UINT Y4,
        _In_ UINT Width4,
        _In_ UINT Height4,
        _In_ UINT List,
        _In_ INT RefIdx,
        _In_ INT Mvx,
        _In_ INT Mvy);

    /* swh264entropy.cpp: residual blocks */
    INT
    ReadCavlcBlock(
        _Out_writes_(MaxCoeff) INT16* Levels,
        _In_ UINT MaxCoeff,
        _In_ INT Nc);

    INT
    ReadCabacBlock(
        _Out_writes_(MaxCoeff) INT16* Levels,
        _In_ UINT MaxCoeff,
        _In_ UINT Category,
        _In_ UINT CodedFlagCtx);

    /* swh264inter.cpp: motion */
    VOID
    PredictMotion(
        _In_ UINT List,
        _In_ INT RefIdx,
        _In_ UINT X4,
        _In_ UINT Y4,
        _In_ UINT Width4,
        _In_ UINT Height4,
        _Out_writes_(2) INT16* Mvp);

    VOID
    PredictSkipMotion(
        _Out_writes_(2) INT16* Mv);

    VOID
    DeriveDirect(
        _In_ UINT Mask);

    VOID
    DeriveDirectSpatial(
        _In_ UINT Mask);

    VOID
    DeriveDirectTemporal(
        _In_ UINT Mask);

    VOID
    PredictInter(VOID);

    VOID
    PredictBlock(
        _In_ UINT X4,
        _In_ UINT Y4,
        _In_ UINT Width4,
        _In_ UINT Height4);

    /* swh264recon.cpp: samples */
    VOID
    GatherEdge(
        _In_ UINT Plane,
        _In_ UINT X,
        _In_ UINT Y,
        _In_ UINT Size,
        _In_ BOOLEAN TopRightInside,
        _Out_ SW_INTRA_EDGE* Edge);

    UINT8*
    LumaAt(
        _In_ UINT X,
        _In_ UINT Y);

    VOID
    AddLuma4x4(
        _In_ UINT Blk,
        _In_ UINT ListIndex);

    VOID
    AddLuma8x8(
        _In_ UINT Block8x8,
        _In_ UINT ListIndex);

    VOID
    AddLumaResidual(VOID);

    VOID
    ReconstructIntra4x4(VOID);

    VOID
    ReconstructIntra8x8(VOID);

    VOID
    ReconstructIntra16x16(VOID);

    VOID
    ReconstructChroma(
        _In_ BOOLEAN IsIntra);

    VOID
    Reconstruct(VOID);

    VOID
    PrepareScaling(VOID);

    /* swh264deblock.cpp */
    VOID
    DeblockPicture(VOID);

    VOID
    DeblockMacroblock(
        _In_ UINT Addr);

    SwMotion&
    MotionAt(
        _In_ UINT X4,
        _In_ UINT Y4)
    {
        return Current->Motion[(MbY * 4 + Y4) * WidthIn4x4 + MbX * 4 + X4];
    }

    std::vector<H264Sps> SpsTable = std::vector<H264Sps>(H264MaxSpsCount);
    std::vector<H264Pps> PpsTable = std::vector<H264Pps>(H264MaxPpsCount);
    H264Sps ActiveSps = {};
    H264Pps ActivePps = {};
    BOOLEAN IsActive = FALSE;
    BOOLEAN IsReorderBumping = TRUE;

    std::vector<SliceRef> Slices;
    std::vector<SwPictureRef> Dpb;
    std::vector<SwPictureRef> Pool;
    SwPictureRef Current;
    INT32 NextPictureId = 1;

    INT32 PrevPocMsb = 0;
    INT32 PrevPocLsb = 0;
    UINT32 PrevFrameNum = 0;
    UINT32 PrevFrameNumOffset = 0;
    UINT32 PrevRefFrameNum = 0;
    UINT32 FrameNumOffset = 0;
    BOOLEAN PrevHadMmco5 = FALSE;
    INT32 MaxLongTermFrameIdx = -1;
    BOOLEAN HasSeenIdr = FALSE;

    /* The picture being decoded */
    std::vector<SwMacroblock> Mbs;
    std::vector<SwSliceFilter> SliceFilters;
    UINT WidthInMbs = 0;
    UINT HeightInMbs = 0;
    UINT WidthIn4x4 = 0;
    INT16 SliceNum = -1;

    /* The slice being decoded */
    H264SliceHeader Header = {};
    std::vector<UINT8> Rbsp;
    SwBitReader Reader;
    SwCabac Cabac;
    BOOLEAN IsCabac = FALSE;
    H264SliceType SliceType = H264SliceI;
    SwPictureRef RefList[2][33];
    UINT RefCount[2] = {};
    INT32 LevelScale4x4[6][6][16];
    INT32 LevelScale8x8[2][6][64];
    INT16 ImplicitWeight[32][32];
    INT LastQpDelta = 0;
    INT QpY = 0;

    /* The macroblock being decoded */
    UINT MbAddr = 0;
    UINT MbX = 0;
    UINT MbY = 0;
    SwMacroblock* Mb = nullptr;
    UINT8 SubMbType[4] = {};
    UINT16 DecodedMask = 0;
    UINT8 Intra16x16Mode = 0;
    SwResidual Residual;
};

/* Tables of 9.2 and 9.3, kept in swh264tables.cpp */
extern const UINT8 SwZigzag4x4[16];
extern const UINT8 SwZigzag8x8[64];
extern const UINT8 SwBlockX[16];
extern const UINT8 SwBlockY[16];
extern const UINT8 SwBlockIndex[4][4];
extern const UINT8 SwRangeLps[64][4];
extern const UINT8 SwTransitionLps[64];
extern const UINT8 SwChromaQp[52];
extern const UINT8 SwIntraCbp[48];
extern const UINT8 SwInterCbp[48];

inline
UINT8
SwClip1(
    _In_ INT Value)
{
    return (UINT8)((Value < 0) ? 0 : ((Value > 255) ? 255 : Value));
}

inline
INT
SwClip3(
    _In_ INT Low,
    _In_ INT High,
    _In_ INT Value)
{
    return (Value < Low) ? Low : ((Value > High) ? High : Value);
}
