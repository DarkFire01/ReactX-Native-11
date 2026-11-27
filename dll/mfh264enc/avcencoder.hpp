/*
 * PROJECT:     ReactX Media Foundation H.264 encoder
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software H.264 encoder: stream structure, rate control and macroblock coding
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <windows.h>

#include <deque>
#include <memory>
#include <vector>

/* Border kept around every picture so motion compensation never leaves the buffer */
constexpr INT AvcLumaPad = 32;
constexpr INT AvcChromaPad = AvcLumaPad / 2;

enum AVC_PICTURE_TYPE
{
    AvcPictureIdr = 0,
    AvcPictureP = 1,
    AvcPictureB = 2,
};

/* Everything about the stream the transform decides from its types and properties */
struct AVC_SETTINGS
{
    UINT Width;
    UINT Height;
    UINT FrameRateNum;
    UINT FrameRateDen;
    UINT ProfileIdc;
    UINT ConstraintFlags;
    UINT LevelIdc;
    UINT SpsId;
    UINT PpsId;
    BOOLEAN HasAspectRatio;
    UINT SarWidth;
    UINT SarHeight;
    BOOLEAN IsInterlaced;
    UINT PicStruct;
    UINT NumRefFrames;
    UINT DefaultRefsL0;
    BOOLEAN AllowFrameNumGaps;
    BOOLEAN HasDeblockingControl;
    BOOLEAN HasReordering;
    UINT BFrames;
    UINT GopSize;
    UINT Lookahead;
    UINT SliceCount;
    UINT Bitrate;
    BOOLEAN IsConstantQp;
    UINT Qp;
    UINT BQpOffset;
    UINT MinQp;
    UINT MaxQp;
};

/* One encoded access unit in decoding order */
struct AVC_SAMPLE
{
    std::vector<UINT8> Data;
    LONGLONG Time;
    LONGLONG Duration;
    LONGLONG DecodeTime;
    AVC_PICTURE_TYPE Type;
    UINT Qp;
};

/* A 4:2:0 picture of whole macroblocks with a border on every side */
class AvcPicture
{
public:
    VOID
    Allocate(
        _In_ UINT WidthInMbs,
        _In_ UINT HeightInMbs);

    /* Copies the outermost samples into the border */
    VOID
    ExtendBorders();

    /* Builds the b, h and j half sample planes of a reference picture */
    VOID
    BuildHalfSamples();

    const UINT8*
    HalfPlane(
        _In_ UINT Index) const
    {
        return HalfOrigin[Index];
    }

    UINT8*
    Plane(
        _In_ UINT Index)
    {
        return Origin[Index];
    }

    INT
    Stride(
        _In_ UINT Index) const
    {
        return Index == 0 ? LumaStride : ChromaStride;
    }

    UINT Width = 0;
    UINT Height = 0;

private:
    std::vector<UINT8> Storage;
    std::vector<UINT8> HalfStorage;
    UINT8* Origin[3] = {};
    UINT8* HalfOrigin[3] = {};
    INT LumaStride = 0;
    INT ChromaStride = 0;
};

class AvcBitWriter
{
public:
    VOID
    WriteBits(
        _In_ UINT32 Value,
        _In_ UINT Count);

    VOID
    WriteUe(
        _In_ UINT32 Value);

    VOID
    WriteSe(
        _In_ INT32 Value);

    /* rbsp_trailing_bits: a stop bit, then zeros to the byte boundary */
    VOID
    WriteTrailingBits();

    SIZE_T
    GetBitCount() const
    {
        return Bytes.size() * 8 + PendingBits;
    }

    const std::vector<UINT8>&
    GetBytes() const
    {
        return Bytes;
    }

    VOID
    Reset()
    {
        Bytes.clear();
        Pending = 0;
        PendingBits = 0;
    }

private:
    std::vector<UINT8> Bytes;
    UINT64 Pending = 0;
    UINT PendingBits = 0;
};

/* Appends a start code, the NAL header and the payload with emulation prevention */
VOID
AvcAppendNal(
    _Inout_ std::vector<UINT8>& Out,
    _In_ UINT RefIdc,
    _In_ UINT Type,
    _In_ const std::vector<UINT8>& Rbsp);

/* The SPS and PPS of the settings, each with a start code */
VOID
AvcWriteParameterSets(
    _In_ const AVC_SETTINGS& Settings,
    _Inout_ std::vector<UINT8>& Out);

/* Number of bits ue(v) and se(v) take */
UINT
AvcUeBits(
    _In_ UINT32 Value);

UINT
AvcSeBits(
    _In_ INT32 Value);

/* QPc for a luma QP (Table 8-15) */
UINT
AvcChromaQp(
    _In_ UINT Qp);

/* residual_block_cavlc(); returns TotalCoeff */
UINT
AvcWriteResidual(
    _Inout_ AvcBitWriter& Bits,
    _In_reads_(MaxCoeff) const INT16* Levels,
    _In_ UINT MaxCoeff,
    _In_ INT Nc);

/* What later macroblocks need to know about a coded one */
struct AVC_MB_INFO
{
    UINT16 Slice;
    BOOLEAN IsIntra;
    BOOLEAN IsSkip;
    INT8 RefIdx[2];
    INT16 Mv[2][2];
    UINT8 Qp;
    UINT8 LumaCoeffs[16];
    UINT8 ChromaCoeffs[2][4];
};

/* Quarter sample luma prediction of a 16x16 block */
VOID
AvcCompensateLuma(
    _In_ AvcPicture* Reference,
    _In_ INT X,
    _In_ INT Y,
    _In_reads_(2) const INT* Mv,
    _Out_writes_(256) UINT8* Pred);

/* Runs the deblocking filter over a reconstructed picture */
VOID
AvcDeblockPicture(
    _Inout_ AvcPicture* Picture,
    _In_ const std::vector<AVC_MB_INFO>& Info,
    _In_ UINT WidthInMbs,
    _In_ UINT HeightInMbs,
    _In_ BOOLEAN FilterSliceEdges);

class AvcEncoder
{
public:
    VOID
    Start(
        _In_ const AVC_SETTINGS& NewSettings);

    VOID
    PushFrame(
        _In_ std::unique_ptr<AvcPicture> Source,
        _In_ LONGLONG Time,
        _In_ LONGLONG Duration,
        _In_ BOOLEAN ForceKey);

    /* Codes every group of pictures that is ready; with Drain, everything queued */
    VOID
    Encode(
        _In_ BOOLEAN Drain,
        _Inout_ std::deque<AVC_SAMPLE>& Out);

    /* Drops queued input; the next picture starts the stream again */
    VOID
    Flush();

    VOID
    SetBitrate(
        _In_ UINT Bitrate)
    {
        Settings.Bitrate = Bitrate;
    }

    VOID
    SetBFrames(
        _In_ UINT Count)
    {
        Settings.BFrames = Count;
    }

    VOID
    SetGopSize(
        _In_ UINT Size)
    {
        Settings.GopSize = Size;
    }

    VOID
    SetConstantQp(
        _In_ BOOLEAN IsConstant,
        _In_ UINT Qp)
    {
        Settings.IsConstantQp = IsConstant;
        if (IsConstant)
            CurrentQp = Qp;
    }

    VOID
    SetQpBounds(
        _In_ UINT MinQp,
        _In_ UINT MaxQp)
    {
        Settings.MinQp = MinQp;
        Settings.MaxQp = MaxQp;
    }

    const AVC_SETTINGS&
    GetSettings() const
    {
        return Settings;
    }

    SIZE_T
    GetQueuedCount() const
    {
        return Queue.size();
    }

private:
    struct QUEUED_FRAME
    {
        std::unique_ptr<AvcPicture> Source;
        LONGLONG Time;
        LONGLONG Duration;
        BOOLEAN ForceKey;
    };

    /* A picture of the current group in coding order; Index counts from the front of the queue */
    struct PLANNED_PICTURE
    {
        SIZE_T Index;
        AVC_PICTURE_TYPE Type;
        UINT DisplayIndex;
    };

    /* Per picture coding state */
    struct PICTURE_CONTEXT
    {
        AVC_PICTURE_TYPE Type;
        AvcPicture* Source;
        AvcPicture* Recon;
        AvcPicture* RefL0;
        AvcPicture* RefL1;
        UINT Qp;
        UINT ChromaQp;
        INT Lambda;
        UINT Slice;

        /* Motion of RefL1, the co-located picture of spatial direct prediction */
        const std::vector<AVC_MB_INFO>* Colocated;
    };

    /* Picks the next IDR picture, or the next anchor and the B pictures before it */
    BOOLEAN
    PlanGroup(
        _In_ BOOLEAN Drain);

    VOID
    EncodePicture(
        _In_ QUEUED_FRAME& Frame,
        _In_ AVC_PICTURE_TYPE Type,
        _In_ UINT DisplayIndex,
        _Inout_ std::deque<AVC_SAMPLE>& Out);

    VOID
    WriteSliceHeader(
        _Inout_ AvcBitWriter& Bits,
        _In_ const PICTURE_CONTEXT& Picture,
        _In_ UINT FirstMb,
        _In_ UINT PocLsb);

    VOID
    WriteSeiMessages(
        _Inout_ std::vector<UINT8>& Out);

    VOID
    CodeMacroblock(
        _Inout_ AvcBitWriter& Bits,
        _In_ const PICTURE_CONTEXT& Picture,
        _In_ UINT MbX,
        _In_ UINT MbY,
        _Inout_ UINT* SkipRun);

    UINT
    ChooseQp(
        _In_ AVC_PICTURE_TYPE Type);

    VOID
    UpdateRateControl(
        _In_ AVC_PICTURE_TYPE Type,
        _In_ SIZE_T Bits);

    /* Neighbor access; nullptr when outside the picture or the current slice */
    const AVC_MB_INFO*
    Neighbor(
        _In_ INT MbX,
        _In_ INT MbY,
        _In_ UINT Slice) const;

    INT
    LumaNc(
        _In_ UINT MbX,
        _In_ UINT MbY,
        _In_ UINT BlockX,
        _In_ UINT BlockY,
        _In_ const AVC_MB_INFO& Current,
        _In_ UINT Slice) const;

    INT
    ChromaNc(
        _In_ UINT MbX,
        _In_ UINT MbY,
        _In_ UINT Component,
        _In_ UINT BlockX,
        _In_ UINT BlockY,
        _In_ const AVC_MB_INFO& Current,
        _In_ UINT Slice) const;

    VOID
    PredictMv(
        _In_ UINT MbX,
        _In_ UINT MbY,
        _In_ UINT List,
        _In_ UINT Slice,
        _Out_writes_(2) INT* Mv) const;

    /* Spatial direct prediction (8.4.1.2.2) of B_Skip and B_Direct_16x16 */
    VOID
    PredictDirect(
        _In_ const PICTURE_CONTEXT& Picture,
        _In_ UINT MbX,
        _In_ UINT MbY,
        _Out_writes_(2) INT* RefIdx,
        _Out_writes_(2) INT (*Mv)[2]) const;

    VOID
    PredictSkipMv(
        _In_ UINT MbX,
        _In_ UINT MbY,
        _In_ UINT Slice,
        _Out_writes_(2) INT* Mv) const;

    UINT
    SearchMotion(
        _In_ const PICTURE_CONTEXT& Picture,
        _In_ AvcPicture* Reference,
        _In_ UINT MbX,
        _In_ UINT MbY,
        _In_reads_(2) const INT* Predicted,
        _In_reads_(2) const INT* Extra,
        _Out_writes_(2) INT* Best);

    AVC_SETTINGS Settings = {};
    UINT WidthInMbs = 0;
    UINT HeightInMbs = 0;

    std::deque<QUEUED_FRAME> Queue;
    std::deque<PLANNED_PICTURE> Plan;
    SIZE_T GroupSize = 0;
    UINT64 InputCount = 0;
    UINT64 CodedCount = 0;
    std::deque<LONGLONG> DecodeTimes;
    std::vector<AVC_MB_INFO> MbInfo;

    /* The last two anchors and their motion; Anchors[1] is the newest */
    std::unique_ptr<AvcPicture> Anchors[2];
    std::vector<AVC_MB_INFO> AnchorMotion[2];
    std::unique_ptr<AvcPicture> Scratch;

    BOOLEAN NeedIdr = TRUE;
    BOOLEAN NeedSei = TRUE;
    UINT FramesSinceIdr = 0;
    UINT CodedSinceIdr = 0;
    UINT FrameNum = 0;
    UINT LastRefFrameNum = 0;
    UINT IdrPicId = 0;

    UINT CurrentQp = 26;
    UINT CodedFrames = 0;
    double AverageBits = 0;
};
