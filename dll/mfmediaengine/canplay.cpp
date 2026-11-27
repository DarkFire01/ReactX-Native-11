/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MIME type and codec answers for CanPlayType
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfmediaengine.hpp"

#include <wchar.h>

/* Containers the engine opens, and whether a codecs list refines the answer */
struct MeContainer
{
    PCWSTR Type;
    MF_MEDIA_ENGINE_CANPLAY Answer;
    BOOLEAN TakesCodecs;
};

static const MeContainer MeContainers[] =
{
    { L"video/mp4", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"audio/mp4", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"video/x-m4v", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"audio/x-m4a", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"video/3gpp", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"audio/3gpp", MF_MEDIA_ENGINE_CANPLAY_MAYBE, TRUE },
    { L"audio/wav", MF_MEDIA_ENGINE_CANPLAY_MAYBE, FALSE },
    { L"audio/x-wav", MF_MEDIA_ENGINE_CANPLAY_MAYBE, FALSE },
    { L"audio/mpeg", MF_MEDIA_ENGINE_CANPLAY_PROBABLY, FALSE },
    { L"audio/mp3", MF_MEDIA_ENGINE_CANPLAY_PROBABLY, FALSE },
    { L"audio/aac", MF_MEDIA_ENGINE_CANPLAY_PROBABLY, FALSE },
    { L"audio/flac", MF_MEDIA_ENGINE_CANPLAY_PROBABLY, FALSE },
};

static
BOOLEAN
MeHasDecoder(
    _In_ REFGUID Category,
    _In_ REFGUID Major,
    _In_ REFGUID Subtype)
{
    MFT_REGISTER_TYPE_INFO Input = { Major, Subtype };
    IMFActivate** Activates = nullptr;
    UINT32 Count = 0;
    UINT32 Index;

    if (FAILED(MFTEnumEx(Category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE |
                         MFT_ENUM_FLAG_SORTANDFILTER, &Input, nullptr, &Activates, &Count)))
    {
        return FALSE;
    }
    for (Index = 0; Index < Count; Index++)
        Activates[Index]->Release();
    CoTaskMemFree(Activates);
    return Count != 0;
}

static
BOOLEAN
MeStartsWith(
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR Prefix)
{
    return _wcsnicmp(Text, Prefix, wcslen(Prefix)) == 0;
}

/* One entry of a codecs parameter, such as avc1.42E01E or mp4a.40.2 */
static
BOOLEAN
MeIsCodecSupported(
    _In_z_ PCWSTR Codec)
{
    if (MeStartsWith(Codec, L"avc1") || MeStartsWith(Codec, L"avc3"))
        return TRUE;
    if (MeStartsWith(Codec, L"mp4a.40.") || _wcsicmp(Codec, L"mp4a.69") == 0 || _wcsicmp(Codec, L"mp4a.6b") == 0 ||
        _wcsicmp(Codec, L"mp3") == 0 || _wcsicmp(Codec, L"flac") == 0)
    {
        return TRUE;
    }
    if (MeStartsWith(Codec, L"hvc1") || MeStartsWith(Codec, L"hev1"))
        return MeHasDecoder(MFT_CATEGORY_VIDEO_DECODER, MFMediaType_Video, MFVideoFormat_HEVC);
    if (MeStartsWith(Codec, L"av01"))
        return MeHasDecoder(MFT_CATEGORY_VIDEO_DECODER, MFMediaType_Video, MFVideoFormat_AV1);
    if (MeStartsWith(Codec, L"vp09"))
        return MeHasDecoder(MFT_CATEGORY_VIDEO_DECODER, MFMediaType_Video, MFVideoFormat_VP90);
    return FALSE;
}

/* Checks each comma separated codec of a codecs parameter value */
static
BOOLEAN
MeAreCodecsSupported(
    _In_z_ PCWSTR Value)
{
    WCHAR Codec[64];
    PCWSTR Cursor = Value;
    BOOLEAN Any = FALSE;

    for (;;)
    {
        SIZE_T Length = 0;

        while (*Cursor == L' ' || *Cursor == L'\t' || *Cursor == L'"' || *Cursor == L',')
            Cursor++;
        if (*Cursor == UNICODE_NULL || *Cursor == L';')
            break;
        while (Cursor[Length] != UNICODE_NULL && Cursor[Length] != L',' && Cursor[Length] != L'"' &&
               Cursor[Length] != L' ' && Cursor[Length] != L';' && Length + 1 < _countof(Codec))
        {
            Codec[Length] = Cursor[Length];
            Length++;
        }
        Codec[Length] = UNICODE_NULL;
        Cursor += Length;
        if (!MeIsCodecSupported(Codec))
            return FALSE;
        Any = TRUE;
    }
    return Any;
}

MF_MEDIA_ENGINE_CANPLAY
MeCanPlayType(
    _In_opt_z_ PCWSTR Type)
{
    WCHAR Container[64];
    PCWSTR Parameters;
    SIZE_T Length;
    UINT Index;

    if (Type == nullptr)
        return MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
    while (*Type == L' ')
        Type++;

    Parameters = wcschr(Type, L';');
    Length = Parameters != nullptr ? static_cast<SIZE_T>(Parameters - Type) : wcslen(Type);
    while (Length != 0 && Type[Length - 1] == L' ')
        Length--;
    if (Length == 0 || Length >= _countof(Container))
        return MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
    wcsncpy_s(Container, Type, Length);

    for (Index = 0; Index < _countof(MeContainers); Index++)
    {
        const MeContainer* Entry = &MeContainers[Index];
        PCWSTR Codecs;

        if (_wcsicmp(Container, Entry->Type) != 0)
            continue;
        if (!Entry->TakesCodecs || Parameters == nullptr)
            return Entry->Answer;

        Codecs = Parameters;
        while ((Codecs = wcschr(Codecs, L';')) != nullptr)
        {
            Codecs++;
            while (*Codecs == L' ')
                Codecs++;
            if (_wcsnicmp(Codecs, L"codecs", 6) != 0)
                continue;
            Codecs += 6;
            while (*Codecs == L' ')
                Codecs++;
            if (*Codecs != L'=')
                continue;
            return MeAreCodecsSupported(Codecs + 1) ? MF_MEDIA_ENGINE_CANPLAY_PROBABLY
                                                    : MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
        }
        return Entry->Answer;
    }
    return MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
}
