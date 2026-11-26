/*
 * PROJECT:     ReactX tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Loading, reporting and sample helpers shared by the transform checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <initguid.h>

#include "mftcheck.hpp"

#include <mfreadwrite.h>
#include <evr.h>
#include <wmcodecdsp.h>

#include <algorithm>
#include <cstdarg>
#include <math.h>

McOptions McConfig;

struct McNamedGuid
{
    const GUID* Guid;
    PCSTR Name;
};

#define MC_NAME(Guid) { &Guid, #Guid }

static const McNamedGuid McNames[] =
{
    MC_NAME(MF_MT_MAJOR_TYPE),
    MC_NAME(MF_MT_SUBTYPE),
    MC_NAME(MF_MT_ALL_SAMPLES_INDEPENDENT),
    MC_NAME(MF_MT_FIXED_SIZE_SAMPLES),
    MC_NAME(MF_MT_COMPRESSED),
    MC_NAME(MF_MT_SAMPLE_SIZE),
    MC_NAME(MF_MT_WRAPPED_TYPE),
    MC_NAME(MF_MT_AUDIO_NUM_CHANNELS),
    MC_NAME(MF_MT_AUDIO_SAMPLES_PER_SECOND),
    MC_NAME(MF_MT_AUDIO_FLOAT_SAMPLES_PER_SECOND),
    MC_NAME(MF_MT_AUDIO_AVG_BYTES_PER_SECOND),
    MC_NAME(MF_MT_AUDIO_BLOCK_ALIGNMENT),
    MC_NAME(MF_MT_AUDIO_BITS_PER_SAMPLE),
    MC_NAME(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE),
    MC_NAME(MF_MT_AUDIO_SAMPLES_PER_BLOCK),
    MC_NAME(MF_MT_AUDIO_CHANNEL_MASK),
    MC_NAME(MF_MT_AUDIO_FOLDDOWN_MATRIX),
    MC_NAME(MF_MT_AUDIO_WMADRC_PEAKREF),
    MC_NAME(MF_MT_AUDIO_WMADRC_PEAKTARGET),
    MC_NAME(MF_MT_AUDIO_WMADRC_AVGREF),
    MC_NAME(MF_MT_AUDIO_WMADRC_AVGTARGET),
    MC_NAME(MF_MT_AUDIO_PREFER_WAVEFORMATEX),
    MC_NAME(MF_MT_AAC_PAYLOAD_TYPE),
    MC_NAME(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION),
    MC_NAME(MF_MT_AUDIO_FLAC_MAX_BLOCK_SIZE),
    MC_NAME(MF_MT_FRAME_SIZE),
    MC_NAME(MF_MT_FRAME_RATE),
    MC_NAME(MF_MT_FRAME_RATE_RANGE_MAX),
    MC_NAME(MF_MT_FRAME_RATE_RANGE_MIN),
    MC_NAME(MF_MT_PIXEL_ASPECT_RATIO),
    MC_NAME(MF_MT_DRM_FLAGS),
    MC_NAME(MF_MT_PAD_CONTROL_FLAGS),
    MC_NAME(MF_MT_SOURCE_CONTENT_HINT),
    MC_NAME(MF_MT_VIDEO_CHROMA_SITING),
    MC_NAME(MF_MT_INTERLACE_MODE),
    MC_NAME(MF_MT_TRANSFER_FUNCTION),
    MC_NAME(MF_MT_VIDEO_PRIMARIES),
    MC_NAME(MF_MT_CUSTOM_VIDEO_PRIMARIES),
    MC_NAME(MF_MT_YUV_MATRIX),
    MC_NAME(MF_MT_VIDEO_LIGHTING),
    MC_NAME(MF_MT_VIDEO_NOMINAL_RANGE),
    MC_NAME(MF_MT_GEOMETRIC_APERTURE),
    MC_NAME(MF_MT_MINIMUM_DISPLAY_APERTURE),
    MC_NAME(MF_MT_PAN_SCAN_APERTURE),
    MC_NAME(MF_MT_PAN_SCAN_ENABLED),
    MC_NAME(MF_MT_AVG_BITRATE),
    MC_NAME(MF_MT_AVG_BIT_ERROR_RATE),
    MC_NAME(MF_MT_MAX_KEYFRAME_SPACING),
    MC_NAME(MF_MT_DEFAULT_STRIDE),
    MC_NAME(MF_MT_PALETTE),
    MC_NAME(MF_MT_USER_DATA),
    MC_NAME(MF_MT_AM_FORMAT_TYPE),
    MC_NAME(MF_MT_MPEG_START_TIME_CODE),
    MC_NAME(MF_MT_MPEG2_PROFILE),
    MC_NAME(MF_MT_MPEG2_LEVEL),
    MC_NAME(MF_MT_MPEG2_FLAGS),
    MC_NAME(MF_MT_MPEG_SEQUENCE_HEADER),
    MC_NAME(MF_MT_MPEG2_STANDARD),
    MC_NAME(MF_MT_MPEG2_TIMECODE),
    MC_NAME(MF_MT_MPEG2_CONTENT_PACKET),
    MC_NAME(MF_MT_H264_MAX_CODEC_CONFIG_DELAY),
    MC_NAME(MF_MT_H264_SUPPORTED_SLICE_MODES),
    MC_NAME(MF_MT_H264_SUPPORTED_SYNC_FRAME_TYPES),
    MC_NAME(MF_MT_H264_RESOLUTION_SCALING),
    MC_NAME(MF_MT_H264_SIMULCAST_SUPPORT),
    MC_NAME(MF_MT_H264_SUPPORTED_RATE_CONTROL_MODES),
    MC_NAME(MF_MT_H264_MAX_MB_PER_SEC),
    MC_NAME(MF_MT_H264_SUPPORTED_USAGES),
    MC_NAME(MF_MT_H264_CAPABILITIES),
    MC_NAME(MF_MT_H264_SVC_CAPABILITIES),
    MC_NAME(MF_MT_H264_USAGE),
    MC_NAME(MF_MT_H264_RATE_CONTROL_MODES),
    MC_NAME(MF_MT_H264_LAYOUT_PER_STREAM),
    MC_NAME(MF_MT_IN_BAND_PARAMETER_SET),
    MC_NAME(MF_MT_MPEG4_TRACK_TYPE),
    MC_NAME(MF_MT_MPEG4_SAMPLE_DESCRIPTION),
    MC_NAME(MF_MT_MPEG4_CURRENT_SAMPLE_ENTRY),
    MC_NAME(MF_MT_ORIGINAL_4CC),
    MC_NAME(MF_MT_ORIGINAL_WAVE_FORMAT_TAG),
    MC_NAME(MF_MT_VIDEO_ROTATION),
    MC_NAME(MF_MT_VIDEO_3D),
    MC_NAME(MF_MT_VIDEO_3D_FORMAT),
    MC_NAME(MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE),
    MC_NAME(MF_MT_DECODER_USE_MAX_RESOLUTION),
    MC_NAME(MF_MT_DECODER_MAX_DPB_COUNT),
    MC_NAME(MF_MT_MAX_LUMINANCE_LEVEL),
    MC_NAME(MF_MT_MAX_FRAME_AVERAGE_LUMINANCE_LEVEL),
    MC_NAME(MF_MT_MAX_MASTERING_LUMINANCE),
    MC_NAME(MF_MT_MIN_MASTERING_LUMINANCE),
    MC_NAME(MF_MT_VIDEO_PROFILE),
    MC_NAME(MF_MT_VIDEO_LEVEL),
    MC_NAME(MF_MT_FORWARD_CUSTOM_NALU),
    MC_NAME(MF_MT_FORWARD_CUSTOM_SEI),
    MC_NAME(MF_MT_VIDEO_NO_FRAME_ORDERING),
    MC_NAME(MF_MT_VIDEO_H264_NO_FMOASO),
    MC_NAME(MF_MT_SPATIAL_AUDIO_MAX_DYNAMIC_OBJECTS),
    MC_NAME(MF_MT_SPATIAL_AUDIO_OBJECT_METADATA_FORMAT_ID),
    MC_NAME(MF_MT_SPATIAL_AUDIO_OBJECT_METADATA_LENGTH),
    MC_NAME(MF_MT_SPATIAL_AUDIO_MAX_METADATA_ITEMS),
    MC_NAME(MF_MT_SPATIAL_AUDIO_MIN_METADATA_ITEM_OFFSET_SPACING),
    MC_NAME(MF_MT_SPATIAL_AUDIO_DATA_PRESENT),
    MC_NAME(MF_TRANSFORM_ASYNC),
    MC_NAME(MF_TRANSFORM_ASYNC_UNLOCK),
    MC_NAME(MF_TRANSFORM_FLAGS_Attribute),
    MC_NAME(MF_TRANSFORM_CATEGORY_Attribute),
    MC_NAME(MFT_TRANSFORM_CLSID_Attribute),
    MC_NAME(MFT_INPUT_TYPES_Attributes),
    MC_NAME(MFT_OUTPUT_TYPES_Attributes),
    MC_NAME(MFT_ENUM_HARDWARE_URL_Attribute),
    MC_NAME(MFT_FRIENDLY_NAME_Attribute),
    MC_NAME(MFT_CONNECTED_STREAM_ATTRIBUTE),
    MC_NAME(MFT_CONNECTED_TO_HW_STREAM),
    MC_NAME(MFT_PREFERRED_OUTPUTTYPE_Attribute),
    MC_NAME(MFT_PROCESS_LOCAL_Attribute),
    MC_NAME(MFT_PREFERRED_ENCODER_PROFILE),
    MC_NAME(MFT_HW_TIMESTAMP_WITH_QPC_Attribute),
    MC_NAME(MFT_FIELDOFUSE_UNLOCK_Attribute),
    MC_NAME(MFT_CODEC_MERIT_Attribute),
    MC_NAME(MFT_ENUM_TRANSCODE_ONLY_ATTRIBUTE),
    MC_NAME(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE),
    MC_NAME(MFT_SUPPORT_3DVIDEO),
    MC_NAME(MFT_DECODER_EXPOSE_OUTPUT_TYPES_IN_NATIVE_ORDER),
    MC_NAME(MFT_DECODER_QUALITY_MANAGEMENT_CUSTOM_CONTROL),
    MC_NAME(MFT_DECODER_QUALITY_MANAGEMENT_RECOVERY_WITHOUT_ARTIFACTS),
    MC_NAME(MFT_REMUX_MARK_I_PICTURE_AS_CLEAN_POINT),
    MC_NAME(MFT_DECODER_FINAL_VIDEO_RESOLUTION_HINT),
    MC_NAME(MFT_ENCODER_SUPPORTS_CONFIG_EVENT),
    MC_NAME(MFT_ENUM_ADAPTER_LUID),
    MC_NAME(MFT_GFX_DRIVER_VERSION_ID_Attribute),
    MC_NAME(MFT_AUDIO_DECODER_DEGRADATION_INFO_ATTRIBUTE),
    MC_NAME(MFT_AUDIO_DECODER_AUDIO_ENDPOINT_ID),
    MC_NAME(MFT_AUDIO_DECODER_SPATIAL_METADATA_CLIENT),
    MC_NAME(MFT_USING_HARDWARE_DRM),
    MC_NAME(MFT_POLICY_SET_AWARE),
    MC_NAME(MFT_ENUM_VIDEO_RENDERER_EXTENSION_PROFILE),
    MC_NAME(MFT_ENUM_ADAPTER_LUID),
    MC_NAME(MF_SA_D3D_AWARE),
    MC_NAME(MF_SA_D3D11_AWARE),
    MC_NAME(MF_SA_REQUIRED_SAMPLE_COUNT),
    MC_NAME(MF_SA_REQUIRED_SAMPLE_COUNT_PROGRESSIVE),
    MC_NAME(MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT),
    MC_NAME(MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT_PROGRESSIVE),
    MC_NAME(MF_SA_D3D11_BINDFLAGS),
    MC_NAME(MF_SA_D3D11_USAGE),
    MC_NAME(MF_SA_D3D11_SHARED),
    MC_NAME(MF_SA_D3D11_SHARED_WITHOUT_MUTEX),
    MC_NAME(MF_SA_D3D11_ALLOW_DYNAMIC_YUV_TEXTURE),
    MC_NAME(MF_SA_D3D11_HW_PROTECTED),
    MC_NAME(MF_SA_BUFFERS_PER_SAMPLE),
    MC_NAME(MF_SA_AUDIO_ENDPOINT_AWARE),
    MC_NAME(MF_LOW_LATENCY),
    MC_NAME(MF_VIDEO_MAX_MB_PER_SEC),
    MC_NAME(MF_DISABLE_FRAME_CORRUPTION_INFO),
    MC_NAME(MF_ENABLE_3DVIDEO_OUTPUT),
    MC_NAME(MF_XVP_DISABLE_FRC),
    MC_NAME(MF_XVP_CALLER_ALLOCATES_OUTPUT),
    MC_NAME(MF_XVP_SAMPLE_LOCK_TIMEOUT),
    MC_NAME(MF_VIDEO_PROCESSOR_ALGORITHM),
    MC_NAME(MFSampleExtension_CleanPoint),
    MC_NAME(MFSampleExtension_Discontinuity),
    MC_NAME(MFSampleExtension_Token),
    MC_NAME(MFSampleExtension_DecodeTimestamp),
    MC_NAME(MFSampleExtension_VideoEncodePictureType),
    MC_NAME(MFSampleExtension_VideoEncodeQP),
    MC_NAME(MFSampleExtension_Interlaced),
    MC_NAME(MFSampleExtension_BottomFieldFirst),
    MC_NAME(MFSampleExtension_RepeatFirstField),
    MC_NAME(MFSampleExtension_SingleField),
    MC_NAME(MFSampleExtension_DerivedFromTopField),
    MC_NAME(MFSampleExtension_FrameCorruption),
    MC_NAME(MFSampleExtension_ForwardedDecodeUnits),
    MC_NAME(MFSampleExtension_ForwardedDecodeUnitType),
    MC_NAME(MFSampleExtension_TargetGlobalLuminance),
    MC_NAME(MFSampleExtension_ChromaOnly),
    MC_NAME(MFSampleExtension_LongTermReferenceFrameInfo),
    MC_NAME(MFSampleExtension_ROIRectangle),
    MC_NAME(MFSampleExtension_MeanAbsoluteDifference),
    MC_NAME(MFSampleExtension_FeatureMap),
    MC_NAME(MFSampleExtension_ChromaOnly),
    MC_NAME(MFSampleExtension_DeviceTimestamp),
    MC_NAME(MFSampleExtension_ClosedCaption_CEA708),
    MC_NAME(MFSampleExtension_VideoDSPMode),
    MC_NAME(MFSampleExtension_3DVideo),
    MC_NAME(MFSampleExtension_3DVideo_SampleFormat),
    MC_NAME(MFSampleExtension_MaxDecodeFrameSize),
    MC_NAME(MFSampleExtension_AccumulatedNonRefPicPercent),
    MC_NAME(MFSampleExtension_Encryption_ProtectionScheme),
    MC_NAME(MFSampleExtension_Content_KeyID),
    MC_NAME(MFSampleExtension_PacketCrossOffsets),
    MC_NAME(MFSampleExtension_Spatial_CameraCoordinateSystem),
    MC_NAME(MFSampleExtension_CaptureMetadata),
    MC_NAME(MFSampleExtension_TargetGlobalLuminance),
    MC_NAME(MFMediaType_Audio),
    MC_NAME(MFMediaType_Video),
    MC_NAME(MFMediaType_Protected),
    MC_NAME(MFMediaType_SAMI),
    MC_NAME(MFMediaType_Script),
    MC_NAME(MFMediaType_Image),
    MC_NAME(MFMediaType_HTML),
    MC_NAME(MFMediaType_Binary),
    MC_NAME(MFMediaType_FileTransfer),
    MC_NAME(MFMediaType_Stream),
    MC_NAME(MFVideoFormat_H264_ES),
    MC_NAME(MFVideoFormat_MPEG2),
    MC_NAME(MFAudioFormat_PCM),
    MC_NAME(MFAudioFormat_Float),
    MC_NAME(MFAudioFormat_AAC),
    MC_NAME(MFAudioFormat_ADTS),
    MC_NAME(MFAudioFormat_MPEG),
    MC_NAME(MFAudioFormat_MP3),
    MC_NAME(MFAudioFormat_Dolby_AC3),
    MC_NAME(MFAudioFormat_Dolby_DDPlus),
    MC_NAME(MFAudioFormat_FLAC),
    MC_NAME(MFAudioFormat_ALAC),
    MC_NAME(MFAudioFormat_Opus),
    MC_NAME(CODECAPI_AVDecVideoAcceleration_H264),
    MC_NAME(CODECAPI_AVDecVideoAcceleration_MPEG2),
    MC_NAME(CODECAPI_AVDecVideoAcceleration_VC1),
    MC_NAME(CODECAPI_AVDecVideoThumbnailGenerationMode),
    MC_NAME(CODECAPI_AVDecVideoMaxCodedWidth),
    MC_NAME(CODECAPI_AVDecVideoMaxCodedHeight),
    MC_NAME(CODECAPI_AVDecNumWorkerThreads),
    MC_NAME(CODECAPI_AVDecSoftwareDynamicFormatChange),
    MC_NAME(CODECAPI_AVDecDisableVideoPostProcessing),
    MC_NAME(CODECAPI_AVDecVideoDropPicWithMissingRef),
    MC_NAME(CODECAPI_AVDecVideoSoftwareDeinterlaceMode),
    MC_NAME(CODECAPI_AVDecVideoFastDecodeMode),
    MC_NAME(CODECAPI_AVDecVideoH264ErrorConcealment),
    MC_NAME(CODECAPI_AVDecVideoMPEG2ErrorConcealment),
    MC_NAME(CODECAPI_AVLowLatencyMode),
    MC_NAME(CODECAPI_AVDecVideoCodecType),
    MC_NAME(CODECAPI_AVDecVideoDXVAMode),
    MC_NAME(CODECAPI_AVDecVideoDXVABusEncryption),
    MC_NAME(CODECAPI_AVDecVideoProcDeinterlaceCSC),
    MC_NAME(CODECAPI_AVDecVideoInputScanType),
    MC_NAME(CODECAPI_AVDecVideoSWPowerLevel),
    MC_NAME(CODECAPI_AVDecVideoMaxCodedWidth),
    MC_NAME(CODECAPI_AVPriorityControl),
    MC_NAME(CODECAPI_AVRealtimeControl),
    MC_NAME(CODECAPI_AVEncCommonRateControlMode),
    MC_NAME(CODECAPI_AVEncCommonQuality),
    MC_NAME(CODECAPI_AVEncCommonQualityVsSpeed),
    MC_NAME(CODECAPI_AVEncCommonMeanBitRate),
    MC_NAME(CODECAPI_AVEncCommonMaxBitRate),
    MC_NAME(CODECAPI_AVEncCommonBufferSize),
    MC_NAME(CODECAPI_AVEncCommonBufferInLevel),
    MC_NAME(CODECAPI_AVEncCommonBufferOutLevel),
    MC_NAME(CODECAPI_AVEncCommonLowLatency),
    MC_NAME(CODECAPI_AVEncCommonMultipassMode),
    MC_NAME(CODECAPI_AVEncCommonPassStart),
    MC_NAME(CODECAPI_AVEncCommonPassEnd),
    MC_NAME(CODECAPI_AVEncCommonRealTime),
    MC_NAME(CODECAPI_AVEncCommonStreamEndHandling),
    MC_NAME(CODECAPI_AVEncCommonQualityVsSpeed),
    MC_NAME(CODECAPI_AVEncMPVGOPSize),
    MC_NAME(CODECAPI_AVEncMPVDefaultBPictureCount),
    MC_NAME(CODECAPI_AVEncMPVProfile),
    MC_NAME(CODECAPI_AVEncMPVLevel),
    MC_NAME(CODECAPI_AVEncMPVGOPOpen),
    MC_NAME(CODECAPI_AVEncMPVGOPSInSeq),
    MC_NAME(CODECAPI_AVEncVideoForceKeyFrame),
    MC_NAME(CODECAPI_AVEncVideoEncodeQP),
    MC_NAME(CODECAPI_AVEncVideoMinQP),
    MC_NAME(CODECAPI_AVEncVideoMaxQP),
    MC_NAME(CODECAPI_AVEncVideoEncodeFrameTypeQP),
    MC_NAME(CODECAPI_AVEncVideoTemporalLayerCount),
    MC_NAME(CODECAPI_AVEncVideoMaxNumRefFrame),
    MC_NAME(CODECAPI_AVEncVideoContentType),
    MC_NAME(CODECAPI_AVEncVideoLTRBufferControl),
    MC_NAME(CODECAPI_AVEncVideoMarkLTRFrame),
    MC_NAME(CODECAPI_AVEncVideoUseLTRFrame),
    MC_NAME(CODECAPI_AVEncVideoRateControlParams),
    MC_NAME(CODECAPI_AVEncVideoSupportedControls),
    MC_NAME(CODECAPI_AVEncVideoSelectLayer),
    MC_NAME(CODECAPI_AVEncVideoMaxTemporalLayers),
    MC_NAME(CODECAPI_AVEncH264CABACEnable),
    MC_NAME(CODECAPI_AVEncH264SPSID),
    MC_NAME(CODECAPI_AVEncH264PPSID),
    MC_NAME(CODECAPI_AVEncSliceControlMode),
    MC_NAME(CODECAPI_AVEncSliceControlSize),
    MC_NAME(CODECAPI_AVEncNumWorkerThreads),
    MC_NAME(CODECAPI_AVEncAdaptiveMode),
    MC_NAME(CODECAPI_AVEncVideoEncodeDimension),
    MC_NAME(CODECAPI_AVEncVideoEncodeOffsetOrigin),
    MC_NAME(CODECAPI_AVEncVideoInputChromaResolution),
    MC_NAME(CODECAPI_AVEncVideoOutputChromaResolution),
    MC_NAME(CODECAPI_AVEncVideoSourceFilmContent),
    MC_NAME(CODECAPI_AVEncVideoInputColorPrimaries),
    MC_NAME(CODECAPI_AVEncProgressiveUpdateTime),
    MC_NAME(CODECAPI_AVEncChromaEncodeMode),
    MC_NAME(CODECAPI_AVEncTileRows),
    MC_NAME(CODECAPI_AVEncTileColumns),
    MC_NAME(CODECAPI_AVEncVideoEnableFramePsnrYuv),
    MC_NAME(CODECAPI_AVEncVideoEnableSpatialAdaptiveQuantization),
    MC_NAME(CODECAPI_AVScenarioInfo),
    MC_NAME(CODECAPI_AVEncMPVDefaultBPictureCount),
    MC_NAME(CODECAPI_AVEncVideoUsage),
    MC_NAME(CODECAPI_AVDecAACDownmixMode),
    MC_NAME(CODECAPI_AVDecAudioDualMono),
    MC_NAME(CODECAPI_AVDecAudioDualMonoReproMode),
    MC_NAME(CODECAPI_AVDecDDDynamicRangeScaleHigh),
    MC_NAME(CODECAPI_AVDecDDDynamicRangeScaleLow),
    MC_NAME(CODECAPI_AVDecDDOperationalMode),
    MC_NAME(CODECAPI_AVDecHEAACDynamicRangeControl),
    MC_NAME(CODECAPI_AVDecCommonOutputFormat),
    MC_NAME(CODECAPI_AVDecCommonInputFormat),
    MC_NAME(CODECAPI_AVDecCommonMeanBitRate),
    MC_NAME(CODECAPI_AVAudioChannelCount),
    MC_NAME(CODECAPI_AVAudioChannelConfig),
    MC_NAME(CODECAPI_AVAudioSampleRate),
    MC_NAME(CODECAPI_AVDecDDStereoDownMixMode),
    MC_NAME(CODECAPI_AVDecDDMatrixDecodingMode),
    MC_NAME(MF_LOW_LATENCY),
};

std::string
McGuidName(
    _In_ REFGUID Guid)
{
    static const GUID FourccBase = { 0x00000000, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
    GUID Base = Guid;
    WCHAR Wide[40];
    CHAR Text[64];
    UINT Index;

    for (const McNamedGuid& Each : McNames)
    {
        if (*Each.Guid == Guid)
            return Each.Name;
    }

    /* Video subtypes are FOURCCs and audio subtypes are format tags over a shared base */
    Base.Data1 = 0;
    if (Base == FourccBase)
    {
        if (Guid.Data1 < 0x10000)
        {
            sprintf_s(Text, "tag:0x%04lX", Guid.Data1);
            return Text;
        }

        for (Index = 0; Index < 4; Index++)
        {
            CHAR Char = (CHAR)(Guid.Data1 >> (Index * 8));

            Text[Index] = (Char >= 0x20 && Char < 0x7F) ? Char : '?';
        }
        Text[4] = 0;
        return std::string("fourcc:") + Text;
    }

    StringFromGUID2(Guid, Wide, _countof(Wide));
    WideCharToMultiByte(CP_UTF8, 0, Wide, -1, Text, sizeof(Text), nullptr, nullptr);
    return Text;
}

std::string
McHr(
    _In_ HRESULT Result)
{
    static const struct
    {
        HRESULT Code;
        PCSTR Name;
    } Known[] =
    {
        { S_OK, "S_OK" },
        { S_FALSE, "S_FALSE" },
        { E_NOTIMPL, "E_NOTIMPL" },
        { E_INVALIDARG, "E_INVALIDARG" },
        { E_POINTER, "E_POINTER" },
        { E_NOINTERFACE, "E_NOINTERFACE" },
        { E_FAIL, "E_FAIL" },
        { E_OUTOFMEMORY, "E_OUTOFMEMORY" },
        { E_UNEXPECTED, "E_UNEXPECTED" },
        { E_ACCESSDENIED, "E_ACCESSDENIED" },
        { CLASS_E_CLASSNOTAVAILABLE, "CLASS_E_CLASSNOTAVAILABLE" },
        { CLASS_E_NOAGGREGATION, "CLASS_E_NOAGGREGATION" },
        { MF_E_NO_MORE_TYPES, "MF_E_NO_MORE_TYPES" },
        { MF_E_INVALIDSTREAMNUMBER, "MF_E_INVALIDSTREAMNUMBER" },
        { MF_E_INVALIDMEDIATYPE, "MF_E_INVALIDMEDIATYPE" },
        { MF_E_INVALIDTYPE, "MF_E_INVALIDTYPE" },
        { MF_E_TRANSFORM_TYPE_NOT_SET, "MF_E_TRANSFORM_TYPE_NOT_SET" },
        { MF_E_TRANSFORM_NEED_MORE_INPUT, "MF_E_TRANSFORM_NEED_MORE_INPUT" },
        { MF_E_TRANSFORM_STREAM_CHANGE, "MF_E_TRANSFORM_STREAM_CHANGE" },
        { MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING, "MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING" },
        { MF_E_NOTACCEPTING, "MF_E_NOTACCEPTING" },
        { MF_E_UNSUPPORTED_D3D_TYPE, "MF_E_UNSUPPORTED_D3D_TYPE" },
        { MF_E_ATTRIBUTENOTFOUND, "MF_E_ATTRIBUTENOTFOUND" },
        { MF_E_BUFFERTOOSMALL, "MF_E_BUFFERTOOSMALL" },
        { MF_E_UNSUPPORTED_SERVICE, "MF_E_UNSUPPORTED_SERVICE" },
        { MF_E_NO_SAMPLE_TIMESTAMP, "MF_E_NO_SAMPLE_TIMESTAMP" },
        { MF_E_NO_SAMPLE_DURATION, "MF_E_NO_SAMPLE_DURATION" },
        { MF_E_TRANSFORM_PROPERTY_VALUE_INCOMPATIBLE, "MF_E_TRANSFORM_PROPERTY_VALUE_INCOMPATIBLE" },
        { MF_E_TRANSFORM_ASYNC_LOCKED, "MF_E_TRANSFORM_ASYNC_LOCKED" },
        { MF_E_SHUTDOWN, "MF_E_SHUTDOWN" },
        { MF_E_TRANSFORM_PROFILE_MISSING, "MF_E_TRANSFORM_PROFILE_MISSING" },
        { MF_E_TRANSFORM_PROFILE_INVALID_OR_CORRUPT, "MF_E_TRANSFORM_PROFILE_INVALID_OR_CORRUPT" },
        { MF_E_UNSUPPORTED_REPRESENTATION, "MF_E_UNSUPPORTED_REPRESENTATION" },
        { MF_E_INVALIDREQUEST, "MF_E_INVALIDREQUEST" },
        { MF_E_OUT_OF_RANGE, "MF_E_OUT_OF_RANGE" },
        { MF_E_INVALIDINDEX, "MF_E_INVALIDINDEX" },
        { MF_E_NOT_INITIALIZED, "MF_E_NOT_INITIALIZED" },
        { MF_E_SAMPLE_HAS_TOO_MANY_BUFFERS, "MF_E_SAMPLE_HAS_TOO_MANY_BUFFERS" },
        { MF_E_UNSUPPORTED_FORMAT, "MF_E_UNSUPPORTED_FORMAT" },
        { MF_E_INVALID_FORMAT, "MF_E_INVALID_FORMAT" },
        { MF_E_TRANSFORM_INPUT_REMAINING, "MF_E_TRANSFORM_INPUT_REMAINING" },
        { MF_E_TRANSFORM_CONFLICTS_WITH_OTHER_CURRENTLY_ENABLED_FEATURES, "MF_E_TRANSFORM_CONFLICTS_WITH_OTHER_CURRENTLY_ENABLED_FEATURES" },
        { MF_E_DXGI_DEVICE_NOT_INITIALIZED, "MF_E_DXGI_DEVICE_NOT_INITIALIZED" },
        { MF_E_HW_MFT_FAILED_START_STREAMING, "MF_E_HW_MFT_FAILED_START_STREAMING" },
        { MF_E_UNSUPPORTED_RATE, "MF_E_UNSUPPORTED_RATE" },
        { (HRESULT)0x8004022A, "VFW_E_TYPE_NOT_ACCEPTED" },
        { MF_E_NOTACCEPTING, "MF_E_NOTACCEPTING" },
    };
    CHAR Text[32];

    for (const auto& Each : Known)
    {
        if (Each.Code == Result)
            return Each.Name;
    }

    sprintf_s(Text, "0x%08lX", (ULONG)Result);
    return Text;
}

VOID
McReport(
    _In_z_ PCSTR Key,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    printf("%s = ", Key);
    va_start(Arguments, Format);
    vprintf(Format, Arguments);
    va_end(Arguments);
    printf("\n");
    fflush(stdout);
}

static
std::string
McDescribeValue(
    _In_ REFGUID Key,
    _In_ const PROPVARIANT& Value)
{
    CHAR Text[160];
    std::string Result;
    ULONG Index;

    switch (Value.vt)
    {
        case VT_UI4:
            sprintf_s(Text, "%lu", Value.ulVal);
            return Text;

        case VT_UI8:
            /* Sizes and ratios pack two UINT32s */
            if (Key == MF_MT_FRAME_SIZE || Key == MF_MT_FRAME_RATE || Key == MF_MT_PIXEL_ASPECT_RATIO ||
                Key == MF_MT_FRAME_RATE_RANGE_MAX || Key == MF_MT_FRAME_RATE_RANGE_MIN)
            {
                sprintf_s(Text, "%lu:%lu", (ULONG)(Value.uhVal.QuadPart >> 32), (ULONG)Value.uhVal.QuadPart);
                return Text;
            }
            sprintf_s(Text, "%llu", Value.uhVal.QuadPart);
            return Text;

        case VT_R8:
            sprintf_s(Text, "%g", Value.dblVal);
            return Text;

        case VT_CLSID:
            return McGuidName(*Value.puuid);

        case VT_LPWSTR:
            WideCharToMultiByte(CP_UTF8, 0, Value.pwszVal, -1, Text, sizeof(Text), nullptr, nullptr);
            return std::string("\"") + Text + "\"";

        case VT_VECTOR | VT_UI1:
            sprintf_s(Text, "blob[%lu]:", Value.caub.cElems);
            Result = Text;
            for (Index = 0; Index < Value.caub.cElems && Index < 48; Index++)
            {
                sprintf_s(Text, "%02x", Value.caub.pElems[Index]);
                Result += Text;
            }
            if (Value.caub.cElems > 48)
                Result += "..";
            return Result;

        case VT_UNKNOWN:
            return "unknown";

        default:
            sprintf_s(Text, "vt%u", Value.vt);
            return Text;
    }
}

static
VOID
McCollectItems(
    _In_ IMFAttributes* Attributes,
    _Out_ std::vector<std::string>& Items)
{
    UINT32 Count = 0;
    UINT32 Index;

    Items.clear();
    if (FAILED(Attributes->GetCount(&Count)))
        return;

    for (Index = 0; Index < Count; Index++)
    {
        PROPVARIANT Value;
        GUID Key;

        PropVariantInit(&Value);
        if (SUCCEEDED(Attributes->GetItemByIndex(Index, &Key, &Value)))
            Items.push_back(McGuidName(Key) + "=" + McDescribeValue(Key, Value));
        PropVariantClear(&Value);
    }

    std::sort(Items.begin(), Items.end());
}

std::string
McDescribeType(
    _In_opt_ IMFAttributes* Type)
{
    std::vector<std::string> Items;
    std::string Text;

    if (Type == nullptr)
        return "null";

    McCollectItems(Type, Items);
    for (const std::string& Item : Items)
    {
        if (!Text.empty())
            Text += " ";
        Text += Item;
    }

    return Text.empty() ? "empty" : Text;
}

VOID
McDumpAttributes(
    _In_z_ PCSTR Key,
    _In_opt_ IMFAttributes* Attributes)
{
    std::vector<std::string> Items;
    std::string Name;

    if (Attributes == nullptr)
    {
        McReport(Key, "null");
        return;
    }

    McCollectItems(Attributes, Items);
    Name = std::string(Key) + ".count";
    McReport(Name.c_str(), "%zu", Items.size());
    for (const std::string& Item : Items)
    {
        Name = std::string(Key) + ".item";
        McReport(Name.c_str(), "%s", Item.c_str());
    }
}

static
HRESULT
McCreateFromModule(
    _In_ HMODULE Module,
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object)
{
    typedef HRESULT (STDAPICALLTYPE* PFN_GET_CLASS_OBJECT)(REFCLSID, REFIID, LPVOID*);
    PFN_GET_CLASS_OBJECT GetClassObject;
    ComPtr<IClassFactory> Factory;
    HRESULT hr;

    *Object = nullptr;
    if (Module == nullptr)
        return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);

    GetClassObject = reinterpret_cast<PFN_GET_CLASS_OBJECT>(GetProcAddress(Module, "DllGetClassObject"));
    if (GetClassObject == nullptr)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    hr = GetClassObject(Clsid, IID_PPV_ARGS(&Factory));
    if (SUCCEEDED(hr))
        hr = Factory->CreateInstance(nullptr, Iid, Object);
    return hr;
}

HRESULT
McCreateSystemObject(
    _In_z_ PCWSTR Dll,
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object)
{
    WCHAR Path[MAX_PATH];

    GetSystemDirectoryW(Path, MAX_PATH);
    wcscat_s(Path, L"\\");
    wcscat_s(Path, Dll);
    return McCreateFromModule(LoadLibraryExW(Path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH), Clsid, Iid, Object);
}

HRESULT
McCreateObject(
    _In_z_ PCWSTR Dll,
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _COM_Outptr_ void** Object)
{
    std::wstring Path;

    if (McConfig.Mft == McRuntime::System)
        return McCreateSystemObject(Dll, Clsid, Iid, Object);

    Path = McConfig.ExeFolder + L"reactx\\" + Dll;
    return McCreateFromModule(LoadLibraryExW(Path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH), Clsid, Iid, Object);
}

HRESULT
McCreateD3DDevice(
    _COM_Outptr_ ID3D11Device** Device)
{
    static const D3D_FEATURE_LEVEL Levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    PFN_D3D11_CREATE_DEVICE Create;
    ComPtr<ID3D10Multithread> Multithread;
    HMODULE D3D11;
    HRESULT hr;

    *Device = nullptr;
    D3D11 = GetModuleHandleW(L"d3d11.dll");
    if (D3D11 == nullptr)
        return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);

    Create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(D3D11, "D3D11CreateDevice"));
    hr = Create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                Levels, _countof(Levels), D3D11_SDK_VERSION, Device, nullptr, nullptr);
    if (SUCCEEDED(hr) && SUCCEEDED((*Device)->QueryInterface(IID_PPV_ARGS(&Multithread))))
        Multithread->SetMultithreadProtected(TRUE);
    return hr;
}

HRESULT
McCreateDeviceManager(
    _In_ ID3D11Device* Device,
    _COM_Outptr_ IMFDXGIDeviceManager** Manager)
{
    UINT Token = 0;
    HRESULT hr;

    hr = MFCreateDXGIDeviceManager(&Token, Manager);
    if (SUCCEEDED(hr))
        hr = (*Manager)->ResetDevice(Device, Token);
    return hr;
}

VOID
McListInputTypes(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform)
{
    CHAR Name[96];
    DWORD Index;
    HRESULT hr;

    for (Index = 0; Index < 64; Index++)
    {
        ComPtr<IMFMediaType> Type;

        hr = Transform->GetInputAvailableType(0, Index, &Type);
        if (FAILED(hr))
        {
            sprintf_s(Name, "%s.end", Key);
            McReport(Name, "%lu %s", Index, McHr(hr).c_str());
            return;
        }

        sprintf_s(Name, "%s.%lu", Key, Index);
        McReport(Name, "%s", McDescribeType(Type.Get()).c_str());
    }
}

VOID
McListOutputTypes(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform)
{
    CHAR Name[96];
    DWORD Index;
    HRESULT hr;

    for (Index = 0; Index < 64; Index++)
    {
        ComPtr<IMFMediaType> Type;

        hr = Transform->GetOutputAvailableType(0, Index, &Type);
        if (FAILED(hr))
        {
            sprintf_s(Name, "%s.end", Key);
            McReport(Name, "%lu %s", Index, McHr(hr).c_str());
            return;
        }

        sprintf_s(Name, "%s.%lu", Key, Index);
        McReport(Name, "%s", McDescribeType(Type.Get()).c_str());
    }
}

VOID
McReportStreamInfo(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform)
{
    MFT_INPUT_STREAM_INFO Input = {};
    MFT_OUTPUT_STREAM_INFO Output = {};
    CHAR Name[96];
    HRESULT hr;

    hr = Transform->GetInputStreamInfo(0, &Input);
    sprintf_s(Name, "%s.input_info", Key);
    McReport(Name, "%s latency=%lld flags=0x%lx size=%lu lookahead=%lu align=%lu", McHr(hr).c_str(), Input.hnsMaxLatency,
             Input.dwFlags, Input.cbSize, Input.cbMaxLookahead, Input.cbAlignment);

    hr = Transform->GetOutputStreamInfo(0, &Output);
    sprintf_s(Name, "%s.output_info", Key);
    McReport(Name, "%s flags=0x%lx size=%lu align=%lu", McHr(hr).c_str(), Output.dwFlags, Output.cbSize, Output.cbAlignment);
}

VOID
McProbeTransform(
    _In_z_ PCSTR Key,
    _In_ IMFTransform* Transform)
{
    static const struct
    {
        PCSTR Name;
        IID Iid;
    } Interfaces[] =
    {
        { "IMFTransform", __uuidof(IMFTransform) },
        { "IMFMediaEventGenerator", __uuidof(IMFMediaEventGenerator) },
        { "IMFShutdown", __uuidof(IMFShutdown) },
        { "ICodecAPI", __uuidof(ICodecAPI) },
        { "IMFGetService", __uuidof(IMFGetService) },
        { "IMFQualityAdvise", __uuidof(IMFQualityAdvise) },
        { "IMFQualityAdvise2", __uuidof(IMFQualityAdvise2) },
        { "IMFRealTimeClient", __uuidof(IMFRealTimeClient) },
        { "IMFRealTimeClientEx", __uuidof(IMFRealTimeClientEx) },
        { "IMFVideoProcessorControl", __uuidof(IMFVideoProcessorControl) },
        { "IMFVideoProcessorControl2", __uuidof(IMFVideoProcessorControl2) },
        { "IMFVideoProcessorControl3", __uuidof(IMFVideoProcessorControl3) },
        { "IMFSampleAllocatorControl", __uuidof(IMFSampleAllocatorControl) },
        { "IMFVideoSampleAllocatorNotify", __uuidof(IMFVideoSampleAllocatorNotify) },
        { "IMFVideoSampleAllocatorNotifyEx", __uuidof(IMFVideoSampleAllocatorNotifyEx) },
        { "IMFAsyncCallback", __uuidof(IMFAsyncCallback) },
        { "IMFAttributes", __uuidof(IMFAttributes) },
        { "IPropertyStore", __uuidof(IPropertyStore) },
        { "IPropertyBag", __uuidof(IPropertyBag) },
        { "IMediaObject", __uuidof(IMediaObject) },
        { "IMFTopologyServiceLookupClient", __uuidof(IMFTopologyServiceLookupClient) },
        { "IMFClockStateSink", __uuidof(IMFClockStateSink) },
        { "IPersist", __uuidof(IPersist) },
        { "IMarshal", __uuidof(IMarshal) },
        { "IAgileObject", __uuidof(IAgileObject) },
        { "IInspectable", __uuidof(IInspectable) },
        { "IMFDXGIDeviceManagerSource", __uuidof(IMFDXGIDeviceManagerSource) },
        { "IMFVideoMediaType", __uuidof(IMFVideoMediaType) },
    };
    ComPtr<IMFAttributes> Attributes;
    DWORD InputMin = 0;
    DWORD InputMax = 0;
    DWORD OutputMin = 0;
    DWORD OutputMax = 0;
    DWORD InputCount = 0;
    DWORD OutputCount = 0;
    DWORD InputId = 0;
    DWORD OutputId = 0;
    CHAR Name[128];
    HRESULT hr;

    for (const auto& Each : Interfaces)
    {
        ComPtr<IUnknown> Found;

        sprintf_s(Name, "%s.qi.%s", Key, Each.Name);
        McReport(Name, "%s", McHr(Transform->QueryInterface(Each.Iid, &Found)).c_str());
    }

    hr = Transform->GetStreamLimits(&InputMin, &InputMax, &OutputMin, &OutputMax);
    sprintf_s(Name, "%s.stream_limits", Key);
    McReport(Name, "%s %lu %lu %lu %lu", McHr(hr).c_str(), InputMin, InputMax, OutputMin, OutputMax);

    hr = Transform->GetStreamCount(&InputCount, &OutputCount);
    sprintf_s(Name, "%s.stream_count", Key);
    McReport(Name, "%s %lu %lu", McHr(hr).c_str(), InputCount, OutputCount);

    hr = Transform->GetStreamIDs(1, &InputId, 1, &OutputId);
    sprintf_s(Name, "%s.stream_ids", Key);
    McReport(Name, "%s", McHr(hr).c_str());

    hr = Transform->GetAttributes(&Attributes);
    sprintf_s(Name, "%s.attributes", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (SUCCEEDED(hr))
        McDumpAttributes(Name, Attributes.Get());

    Attributes.Reset();
    hr = Transform->GetInputStreamAttributes(0, &Attributes);
    sprintf_s(Name, "%s.input_attributes", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (SUCCEEDED(hr))
        McDumpAttributes(Name, Attributes.Get());

    Attributes.Reset();
    hr = Transform->GetOutputStreamAttributes(0, &Attributes);
    sprintf_s(Name, "%s.output_attributes", Key);
    McReport(Name, "%s", McHr(hr).c_str());
    if (SUCCEEDED(hr))
        McDumpAttributes(Name, Attributes.Get());

    sprintf_s(Name, "%s.fresh", Key);
    McReportStreamInfo(Name, Transform);

    sprintf_s(Name, "%s.input_types", Key);
    McListInputTypes(Name, Transform);

    sprintf_s(Name, "%s.output_types_untyped", Key);
    McListOutputTypes(Name, Transform);

    {
        ComPtr<IMFMediaType> Current;

        hr = Transform->GetInputCurrentType(0, &Current);
        sprintf_s(Name, "%s.input_current", Key);
        McReport(Name, "%s", McHr(hr).c_str());
        Current.Reset();
        hr = Transform->GetOutputCurrentType(0, &Current);
        sprintf_s(Name, "%s.output_current", Key);
        McReport(Name, "%s", McHr(hr).c_str());
    }

    {
        DWORD Flags = 0;

        hr = Transform->GetInputStatus(0, &Flags);
        sprintf_s(Name, "%s.input_status", Key);
        McReport(Name, "%s 0x%lx", McHr(hr).c_str(), Flags);
        Flags = 0;
        hr = Transform->GetOutputStatus(&Flags);
        sprintf_s(Name, "%s.output_status", Key);
        McReport(Name, "%s 0x%lx", McHr(hr).c_str(), Flags);
    }

    {
        static const struct
        {
            PCSTR Name;
            MFT_MESSAGE_TYPE Message;
        } Messages[] =
        {
            { "flush", MFT_MESSAGE_COMMAND_FLUSH },
            { "drain", MFT_MESSAGE_COMMAND_DRAIN },
            { "marker", MFT_MESSAGE_COMMAND_MARKER },
            { "set_d3d_null", MFT_MESSAGE_SET_D3D_MANAGER },
            { "drop_samples", MFT_MESSAGE_DROP_SAMPLES },
            { "tick", MFT_MESSAGE_COMMAND_TICK },
            { "flush_output", MFT_MESSAGE_COMMAND_FLUSH_OUTPUT_STREAM },
            { "release_resources", MFT_MESSAGE_NOTIFY_RELEASE_RESOURCES },
            { "reacquire_resources", MFT_MESSAGE_NOTIFY_REACQUIRE_RESOURCES },
            { "event", MFT_MESSAGE_NOTIFY_EVENT },
            { "set_output_stream_state", MFT_MESSAGE_COMMAND_SET_OUTPUT_STREAM_STATE },
        };

        /* The streaming notifications crash the system H.264 decoder before types are set */
        for (const auto& Each : Messages)
        {
            sprintf_s(Name, "%s.untyped_message.%s", Key, Each.Name);
            McReport(Name, "%s", McHr(Transform->ProcessMessage(Each.Message, 0)).c_str());
        }
    }
}

HRESULT
McMakeMemorySample(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ DWORD Size,
    _In_ LONGLONG Time,
    _In_ LONGLONG Duration,
    _COM_Outptr_ IMFSample** Sample)
{
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Bytes = nullptr;
    HRESULT hr;

    *Sample = nullptr;
    hr = MFCreateMemoryBuffer(Size, &Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Bytes, nullptr, nullptr);
    if (SUCCEEDED(hr))
    {
        memcpy(Bytes, Data, Size);
        Buffer->Unlock();
        hr = Buffer->SetCurrentLength(Size);
    }
    if (SUCCEEDED(hr))
        hr = MFCreateSample(Sample);
    if (SUCCEEDED(hr))
        hr = (*Sample)->AddBuffer(Buffer.Get());
    if (SUCCEEDED(hr) && Time >= 0)
        hr = (*Sample)->SetSampleTime(Time);
    if (SUCCEEDED(hr) && Duration > 0)
        hr = (*Sample)->SetSampleDuration(Duration);
    return hr;
}

HRESULT
McReadSample(
    _In_ IMFSample* Sample,
    _Out_ std::vector<UINT8>& Data)
{
    ComPtr<IMFMediaBuffer> Buffer;
    BYTE* Bytes = nullptr;
    DWORD Length = 0;
    HRESULT hr;

    Data.clear();
    hr = Sample->ConvertToContiguousBuffer(&Buffer);
    if (SUCCEEDED(hr))
        hr = Buffer->Lock(&Bytes, nullptr, &Length);
    if (SUCCEEDED(hr))
    {
        Data.assign(Bytes, Bytes + Length);
        Buffer->Unlock();
    }

    return hr;
}

UINT32
McCrc32(
    _In_reads_bytes_(Size) const VOID* Data,
    _In_ SIZE_T Size)
{
    static UINT32 Table[256];
    const UINT8* Bytes = static_cast<const UINT8*>(Data);
    UINT32 Crc = 0xFFFFFFFF;
    SIZE_T Index;

    if (Table[1] == 0)
    {
        for (UINT32 Entry = 0; Entry < 256; Entry++)
        {
            UINT32 Value = Entry;

            for (UINT Bit = 0; Bit < 8; Bit++)
                Value = (Value & 1) ? (Value >> 1) ^ 0xEDB88320 : Value >> 1;
            Table[Entry] = Value;
        }
    }

    for (Index = 0; Index < Size; Index++)
        Crc = Table[(Crc ^ Bytes[Index]) & 0xFF] ^ (Crc >> 8);

    return Crc ^ 0xFFFFFFFF;
}

VOID
McMakePattern(
    _Out_ std::vector<UINT8>& Frame,
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Index)
{
    UINT8* Chroma;
    UINT Row;
    UINT Column;

    Frame.resize((SIZE_T)Width * Height * 3 / 2);
    Chroma = Frame.data() + (SIZE_T)Width * Height;

    /* A diagonal gradient that scrolls, with a bright square moving across it */
    for (Row = 0; Row < Height; Row++)
    {
        for (Column = 0; Column < Width; Column++)
        {
            UINT Value = 16 + ((Row + Column + Index * 4) % 200);
            UINT SquareX = (Index * 7) % (Width > 64 ? Width - 64 : 1);
            UINT SquareY = (Index * 3) % (Height > 64 ? Height - 64 : 1);

            if (Column >= SquareX && Column < SquareX + 64 && Row >= SquareY && Row < SquareY + 64)
                Value = 235;
            Frame[(SIZE_T)Row * Width + Column] = (UINT8)Value;
        }
    }

    for (Row = 0; Row < Height / 2; Row++)
    {
        for (Column = 0; Column < Width / 2; Column++)
        {
            Chroma[(SIZE_T)Row * Width + Column * 2] = (UINT8)(64 + ((Column + Index) % 128));
            Chroma[(SIZE_T)Row * Width + Column * 2 + 1] = (UINT8)(64 + ((Row * 2 + Index) % 128));
        }
    }
}

double
McPsnr(
    _In_reads_(Count) const UINT8* First,
    _In_reads_(Count) const UINT8* Second,
    _In_ SIZE_T Count)
{
    double Error = 0;
    SIZE_T Index;

    for (Index = 0; Index < Count; Index++)
    {
        double Delta = (double)First[Index] - (double)Second[Index];

        Error += Delta * Delta;
    }

    if (Error == 0 || Count == 0)
        return 99.0;

    return 10.0 * log10(255.0 * 255.0 / (Error / (double)Count));
}

HRESULT
McEncodeReferenceH264(
    _In_ UINT Width,
    _In_ UINT Height,
    _In_ UINT Frames,
    _In_ UINT32 Profile,
    _In_ UINT32 BFrames,
    _Out_ std::vector<McUnit>& Units)
{
    ComPtr<IMFTransform> Encoder;
    ComPtr<IMFMediaType> Input;
    ComPtr<IMFMediaType> Output;
    ComPtr<ICodecAPI> Codec;
    std::vector<UINT8> Frame;
    LONGLONG Duration = 333333;
    UINT Index;
    BOOLEAN Draining = FALSE;
    VARIANT Value;
    HRESULT hr;

    Units.clear();
    hr = McCreateSystemObject(L"mfh264enc.dll", CLSID_CMSH264EncoderMFT, IID_PPV_ARGS(&Encoder));
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(Encoder.As(&Codec)))
    {
        VariantInit(&Value);
        Value.vt = VT_UI4;
        Value.ulVal = BFrames;
        Codec->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &Value);
        Value.ulVal = 15;
        Codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &Value);
    }

    MFCreateMediaType(&Output);
    Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    Output->SetUINT32(MF_MT_AVG_BITRATE, Width * Height * 4);
    MFSetAttributeSize(Output.Get(), MF_MT_FRAME_SIZE, Width, Height);
    MFSetAttributeRatio(Output.Get(), MF_MT_FRAME_RATE, 30, 1);
    MFSetAttributeRatio(Output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    Output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    Output->SetUINT32(MF_MT_MPEG2_PROFILE, Profile);
    hr = Encoder->SetOutputType(0, Output.Get(), 0);
    if (FAILED(hr))
        return hr;

    MFCreateMediaType(&Input);
    Input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    Input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(Input.Get(), MF_MT_FRAME_SIZE, Width, Height);
    MFSetAttributeRatio(Input.Get(), MF_MT_FRAME_RATE, 30, 1);
    Input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    hr = Encoder->SetInputType(0, Input.Get(), 0);
    if (FAILED(hr))
        return hr;

    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    for (Index = 0; Index <= Frames; Index++)
    {
        if (Index < Frames)
        {
            ComPtr<IMFSample> Sample;

            McMakePattern(Frame, Width, Height, Index);
            hr = McMakeMemorySample(Frame.data(), (DWORD)Frame.size(), Index * Duration, Duration, &Sample);
            if (SUCCEEDED(hr))
                hr = Encoder->ProcessInput(0, Sample.Get(), 0);
            if (FAILED(hr))
                return hr;
        }
        else
        {
            Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            Encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
            Draining = TRUE;
        }

        for (;;)
        {
            MFT_OUTPUT_STREAM_INFO Info = {};
            MFT_OUTPUT_DATA_BUFFER Buffer = {};
            ComPtr<IMFMediaBuffer> Memory;
            ComPtr<IMFSample> Sample;
            DWORD Status = 0;
            McUnit Unit;
            UINT32 Clean = 0;

            Encoder->GetOutputStreamInfo(0, &Info);
            MFCreateSample(&Sample);
            MFCreateMemoryBuffer(std::max<DWORD>(Info.cbSize, Width * Height * 2), &Memory);
            Sample->AddBuffer(Memory.Get());
            Buffer.pSample = Sample.Get();

            hr = Encoder->ProcessOutput(0, 1, &Buffer, &Status);
            if (Buffer.pEvents != nullptr)
                Buffer.pEvents->Release();
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                break;
            if (FAILED(hr))
                return hr;

            McReadSample(Sample.Get(), Unit.Data);
            Sample->GetSampleTime(&Unit.Time);
            Sample->GetSampleDuration(&Unit.Duration);
            Sample->GetUINT32(MFSampleExtension_CleanPoint, &Clean);
            Unit.IsKey = Clean != 0;
            Units.push_back(std::move(Unit));
        }
    }

    UNREFERENCED_PARAMETER(Draining);
    Encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    return S_OK;
}
