/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DCompressShaders and D3DDecompressShaders on top of cabinet.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include <fcntl.h>
#include <fci.h>
#include <fdi.h>

/* Packed data header: tag, two version words, reserved, shader count, reserved */
#define HC_PACK_TAG HC_FOURCC('B', 'S', 'C', 'D')
#define HC_PACK_HEADER_SIZE 32

/* Tag used for a shader that is stored whole because it is not a container */
#define HC_PACK_WHOLE HC_FOURCC('0', '0', '0', '0')

/* Distinct part tags one packed stream can hold */
#define HC_PACK_MAX_TAGS 20

/* Errno style codes the cabinet callbacks report */
#define HC_CAB_EBADF 9
#define HC_CAB_ENOMEM 12
#define HC_CAB_EINVAL 22

/* Name of the cabinet FCI writes and FDI reads back */
static const char HcPackCabinetName[] = "D3DCompressedData";

/* Signature chunk with no elements */
static const UINT HcEmptySignature[2] = { 0, 8 };

/* Cabinet entry points, resolved at run time */
struct HC_CABINET_API
{
    HMODULE Module;
    decltype(&FCICreate) FciCreate;
    decltype(&FCIAddFile) FciAddFile;
    decltype(&FCIFlushCabinet) FciFlushCabinet;
    decltype(&FCIDestroy) FciDestroy;
    decltype(&FDICreate) FdiCreate;
    decltype(&FDICopy) FdiCopy;
    decltype(&FDIDestroy) FdiDestroy;
};

static HRESULT
HcCabinetLoad(
    _Out_ HC_CABINET_API* Api)
{
    HMODULE Module;
    DWORD Error;

    ZeroMemory(Api, sizeof(*Api));
    Module = LoadLibraryExW(L"cabinet.dll", nullptr, 0);
    if (Module == nullptr)
    {
        Error = GetLastError();
        return HRESULT_FROM_WIN32(Error);
    }

    Api->FciCreate = reinterpret_cast<decltype(Api->FciCreate)>(GetProcAddress(Module, "FCICreate"));
    Api->FciAddFile = reinterpret_cast<decltype(Api->FciAddFile)>(GetProcAddress(Module, "FCIAddFile"));
    Api->FciFlushCabinet = reinterpret_cast<decltype(Api->FciFlushCabinet)>(GetProcAddress(Module, "FCIFlushCabinet"));
    Api->FciDestroy = reinterpret_cast<decltype(Api->FciDestroy)>(GetProcAddress(Module, "FCIDestroy"));
    Api->FdiCreate = reinterpret_cast<decltype(Api->FdiCreate)>(GetProcAddress(Module, "FDICreate"));
    Api->FdiCopy = reinterpret_cast<decltype(Api->FdiCopy)>(GetProcAddress(Module, "FDICopy"));
    Api->FdiDestroy = reinterpret_cast<decltype(Api->FdiDestroy)>(GetProcAddress(Module, "FDIDestroy"));

    if (Api->FciCreate == nullptr || Api->FciAddFile == nullptr || Api->FciFlushCabinet == nullptr ||
        Api->FciDestroy == nullptr || Api->FdiCreate == nullptr || Api->FdiCopy == nullptr ||
        Api->FdiDestroy == nullptr)
    {
        FreeLibrary(Module);
        return E_FAIL;
    }

    Api->Module = Module;
    return S_OK;
}

static VOID
HcCabinetUnload(
    _Inout_ HC_CABINET_API* Api)
{
    if (Api->Module != nullptr)
        FreeLibrary(Api->Module);
    Api->Module = nullptr;
}

/* In memory file handed to FCI and FDI in place of a disk file */
class HcCabFile
{
public:
    std::string Name;
    std::vector<BYTE> Owned;
    const BYTE* View = nullptr;
    UINT ViewSize = 0;
    BOOL UsesView = FALSE;
    BOOL ReadOnly = FALSE;
    UINT Position = 0;

    /* Set for files FDI extracts */
    ID3DBlob** Slot = nullptr;
    UINT Shader = 0;
    UINT Tag = 0;

    const BYTE* Bytes(VOID) const { return UsesView ? View : Owned.data(); }
    UINT Length(VOID) const { return UsesView ? ViewSize : (UINT)Owned.size(); }

    VOID
    Attach(
        _In_reads_bytes_opt_(Size) const BYTE* Data,
        _In_ UINT Size)
    {
        Owned.clear();
        View = Data;
        ViewSize = Size;
        UsesView = TRUE;
        ReadOnly = TRUE;
        Position = 0;
    }

    BOOL
    Extend(
        _In_ UINT64 NewLength)
    {
        if (UsesView || NewLength > MAXUINT)
            return FALSE;

        Owned.resize((SIZE_T)NewLength, 0);
        return TRUE;
    }
};

static HcCabFile*
HcCabFileCreate(
    _In_z_ const char* Name,
    _In_ int Flags,
    _Out_opt_ int* Error)
{
    HcCabFile* File;
    int Status = HC_CAB_EINVAL;

    File = nullptr;
    if ((Flags & _O_BINARY) && !(Flags & ~(_O_BINARY | _O_RDWR | _O_WRONLY | _O_CREAT | _O_TRUNC | _O_EXCL | _O_TEMPORARY)))
    {
        File = new (std::nothrow) HcCabFile();
        Status = HC_CAB_ENOMEM;
        if (File != nullptr)
        {
            File->Name = Name;
            File->ReadOnly = (Flags & (_O_RDWR | _O_WRONLY)) == 0;
            Status = 0;
        }
    }

    if (Error != nullptr)
        *Error = Status;
    return File;
}

static UINT
HcCabFileRead(
    _Inout_ HcCabFile* File,
    _Out_writes_bytes_(Count) void* Buffer,
    _In_ UINT Count)
{
    UINT Length = File->Length();
    UINT Copied;

    if (File->Position >= Length)
        return 0;

    Copied = std::min(Length - File->Position, Count);
    memcpy(Buffer, File->Bytes() + File->Position, Copied);
    File->Position += Copied;
    return Copied;
}

static UINT
HcCabFileWrite(
    _Inout_ HcCabFile* File,
    _In_reads_bytes_(Count) const void* Buffer,
    _In_ UINT Count,
    _Out_ int* Error)
{
    UINT64 End = (UINT64)File->Position + Count;

    if (File->ReadOnly || End > MAXUINT)
    {
        *Error = HC_CAB_EINVAL;
        return (UINT)-1;
    }

    if (End > File->Length() && !File->Extend(End))
    {
        *Error = HC_CAB_ENOMEM;
        return (UINT)-1;
    }

    memcpy(File->Owned.data() + File->Position, Buffer, Count);
    File->Position += Count;
    *Error = 0;
    return Count;
}

static LONG
HcCabFileSeek(
    _Inout_ HcCabFile* File,
    _In_ LONG Distance,
    _In_ int Origin,
    _Out_ int* Error)
{
    UINT64 Target;

    *Error = HC_CAB_EINVAL;
    if (Origin == SEEK_SET)
    {
        Target = (UINT)Distance;
    }
    else if (Origin == SEEK_CUR)
    {
        if (Distance < 0 || (UINT64)File->Position + (UINT)Distance > MAXUINT)
            return -1;
        Target = (UINT64)File->Position + (UINT)Distance;
    }
    else
    {
        /* The end relative form counts back from the end */
        if (Origin != SEEK_END || Distance < 0 || (UINT)Distance > File->Length())
            return -1;
        Target = File->Length() - (UINT)Distance;
    }

    if (Target > File->Length() && !File->Extend(Target))
    {
        *Error = HC_CAB_ENOMEM;
        return -1;
    }

    File->Position = (UINT)Target;
    *Error = 0;
    return (LONG)Target;
}

/* Writes the cabinet file name for one part: a marker, the tag and the shader index */
static BOOL
HcPackPartName(
    _In_ char Marker,
    _In_ UINT Tag,
    _In_ UINT Shader,
    _Out_writes_z_(Capacity) char* Name,
    _In_ UINT Capacity)
{
    UINT Used;

    if (Capacity < 6)
        return FALSE;

    Name[0] = Marker;
    for (UINT Index = 0; Index < 4; Index++)
        Name[1 + Index] = (char)((Tag >> (8 * Index)) & 0x7F);

    /* Six bits per digit, low digit first, always at least one digit */
    Used = 5;
    do
    {
        if (Used + 1 >= Capacity)
            return FALSE;
        Name[Used++] = (char)('!' + (Shader & 0x3F));
        Shader >>= 6;
    } while (Shader != 0);

    Name[Used] = '\0';
    return TRUE;
}

static UINT
HcPackParseName(
    _In_z_ const char* Name,
    _Out_ UINT* Tag)
{
    SIZE_T Length = strlen(Name + 5);
    UINT Shader = 0;

    *Tag = (UINT)(BYTE)Name[1] | ((UINT)(BYTE)Name[2] << 8) | ((UINT)(BYTE)Name[3] << 16) | ((UINT)(BYTE)Name[4] << 24);
    while (Length-- != 0)
        Shader = (Shader << 6) | (UINT)(BYTE)(Name[5 + Length] - '!');

    return Shader;
}

static void*
DIAMONDAPI
HcCabAlloc(
    _In_ ULONG Size)
{
    return new (std::nothrow) BYTE[Size];
}

static void
DIAMONDAPI
HcCabFree(
    _In_opt_ void* Memory)
{
    delete[] static_cast<BYTE*>(Memory);
}

/* Compression side */

struct HC_PACK_PART
{
    UINT Shader;
    UINT Size;
    const BYTE* Data;
};

struct HC_PACK_GROUP
{
    UINT Tag;
    std::vector<HC_PACK_PART> Parts;
};

struct HC_PACK_STATE
{
    UINT NextTemp;
    std::vector<HC_PACK_GROUP> Groups;
    HcCabFile* Cabinet;
};

static HRESULT
HcPackAddPart(
    _Inout_ HC_PACK_STATE* State,
    _In_ UINT Shader,
    _In_ UINT Tag,
    _In_ UINT Size,
    _In_reads_bytes_(Size) const BYTE* Data)
{
    HC_PACK_GROUP* Group = nullptr;
    HC_PACK_PART Part = { Shader, Size, Data };
    SIZE_T Slot;

    for (HC_PACK_GROUP& Candidate : State->Groups)
    {
        if (Candidate.Tag == Tag)
        {
            Group = &Candidate;
            break;
        }
    }

    if (Group == nullptr)
    {
        if (State->Groups.size() >= HC_PACK_MAX_TAGS)
            return E_FAIL;

        State->Groups.push_back(HC_PACK_GROUP());
        Group = &State->Groups.back();
        Group->Tag = Tag;
    }

    /* Smaller parts first; a new part goes ahead of equal sized ones */
    Slot = 0;
    while (Slot < Group->Parts.size() && Part.Size > Group->Parts[Slot].Size)
        Slot++;

    Group->Parts.insert(Group->Parts.begin() + Slot, Part);
    return S_OK;
}

static BOOL
HcPackIsDroppedPart(
    _In_ UINT Tag,
    _In_ UINT Size,
    _In_reads_bytes_(Size) const BYTE* Data)
{
    switch (Tag)
    {
        case HC_TAG_SMID:
        case HC_TAG_RDEF:
        case HC_TAG_PERF:
        case HC_TAG_SDBG:
        case HC_TAG_SDTL:
        case HC_TAG_STAT:
            return TRUE;

        case HC_TAG_ISGN:
        case HC_TAG_OSGN:
            return Size == sizeof(HcEmptySignature) && memcmp(Data, HcEmptySignature, sizeof(HcEmptySignature)) == 0;

        default:
            return FALSE;
    }
}

static INT_PTR
DIAMONDAPI
HcFciOpen(
    _In_z_ LPSTR Name,
    _In_ int Flags,
    _In_ int Mode,
    _Out_ int* Error,
    _In_ void* Context)
{
    HC_PACK_STATE* State = static_cast<HC_PACK_STATE*>(Context);
    HcCabFile* File;
    UINT Tag;
    UINT Shader;

    File = HcCabFileCreate(Name, Flags, Error);
    if (File == nullptr)
        return -1;

    if (Name[0] == 'D' && File->ReadOnly)
        File->Attach(nullptr, 0);

    if (Name[0] != 'S' || !File->ReadOnly)
        return (INT_PTR)File;

    /* Source parts are read straight out of the caller's bytecode */
    Shader = HcPackParseName(Name, &Tag);
    for (const HC_PACK_GROUP& Group : State->Groups)
    {
        if (Group.Tag != Tag)
            continue;

        for (const HC_PACK_PART& Part : Group.Parts)
        {
            if (Part.Shader == Shader)
            {
                File->Attach(Part.Data, Part.Size);
                return (INT_PTR)File;
            }
        }
    }

    delete File;
    *Error = HC_CAB_EBADF;
    return -1;
}

static UINT
DIAMONDAPI
HcFciRead(
    _In_ INT_PTR Handle,
    _Out_writes_bytes_(Count) void* Buffer,
    _In_ UINT Count,
    _Out_ int* Error,
    _In_ void* Context)
{
    *Error = 0;
    return HcCabFileRead(reinterpret_cast<HcCabFile*>(Handle), Buffer, Count);
}

static UINT
DIAMONDAPI
HcFciWrite(
    _In_ INT_PTR Handle,
    _In_reads_bytes_(Count) void* Buffer,
    _In_ UINT Count,
    _Out_ int* Error,
    _In_ void* Context)
{
    return HcCabFileWrite(reinterpret_cast<HcCabFile*>(Handle), Buffer, Count, Error);
}

static int
DIAMONDAPI
HcFciClose(
    _In_ INT_PTR Handle,
    _Out_ int* Error,
    _In_ void* Context)
{
    HcCabFile* File = reinterpret_cast<HcCabFile*>(Handle);
    HC_PACK_STATE* State = static_cast<HC_PACK_STATE*>(Context);

    /* The finished cabinet outlives its handle */
    if (File->Name[0] == 'D')
        State->Cabinet = File;
    else
        delete File;

    *Error = 0;
    return 0;
}

static LONG
DIAMONDAPI
HcFciSeek(
    _In_ INT_PTR Handle,
    _In_ LONG Distance,
    _In_ int Origin,
    _Out_ int* Error,
    _In_ void* Context)
{
    return HcCabFileSeek(reinterpret_cast<HcCabFile*>(Handle), Distance, Origin, Error);
}

static int
DIAMONDAPI
HcFciDelete(
    _In_z_ LPSTR Name,
    _Out_ int* Error,
    _In_ void* Context)
{
    if (Name[0] != 'T')
    {
        *Error = HC_CAB_EINVAL;
        return -1;
    }

    *Error = 0;
    return 0;
}

static BOOL
DIAMONDAPI
HcFciGetTempFile(
    _Out_writes_z_(Capacity) char* Name,
    _In_ int Capacity,
    _In_ void* Context)
{
    HC_PACK_STATE* State = static_cast<HC_PACK_STATE*>(Context);

    return HcPackPartName('T', HC_FOURCC(' ', ' ', ' ', ' '), State->NextTemp++, Name, (UINT)Capacity);
}

static INT_PTR
DIAMONDAPI
HcFciGetOpenInfo(
    _In_z_ LPSTR Name,
    _Out_ USHORT* Date,
    _Out_ USHORT* Time,
    _Out_ USHORT* Attributes,
    _Out_ int* Error,
    _In_ void* Context)
{
    *Date = 0;
    *Time = 0;
    *Attributes = 0;
    return HcFciOpen(Name, _O_RDONLY | _O_BINARY, 0, Error, Context);
}

static int
DIAMONDAPI
HcFciFilePlaced(
    _In_ PCCAB Cab,
    _In_z_ LPSTR Name,
    _In_ LONG Size,
    _In_ BOOL Continuation,
    _In_ void* Context)
{
    return 0;
}

static BOOL
DIAMONDAPI
HcFciNextCabinet(
    _In_ PCCAB Cab,
    _In_ ULONG PreviousSize,
    _In_ void* Context)
{
    return FALSE;
}

static LONG
DIAMONDAPI
HcFciStatus(
    _In_ UINT Kind,
    _In_ ULONG Value1,
    _In_ ULONG Value2,
    _In_ void* Context)
{
    return 1;
}

static HRESULT
HcPackWrite(
    _In_ const HC_CABINET_API* Api,
    _Inout_ HC_PACK_STATE* State,
    _In_ UINT ShaderCount,
    _Outptr_ ID3DBlob** Output)
{
    ERF Erf;
    CCAB Cab;
    HFCI Fci;
    char Name[50];
    HcBlob* Blob;
    BYTE* Bytes;
    UINT Length;
    HRESULT hr;

    ZeroMemory(&Erf, sizeof(Erf));
    ZeroMemory(&Cab, sizeof(Cab));
    Cab.cb = 0x7FFFFFFF;
    Cab.cbFolderThresh = 0x7FFFFFFF;
    strcpy_s(Cab.szCab, sizeof(Cab.szCab), HcPackCabinetName);

    Fci = Api->FciCreate(&Erf, HcFciFilePlaced, HcCabAlloc, HcCabFree, HcFciOpen, HcFciRead, HcFciWrite,
                         HcFciClose, HcFciSeek, HcFciDelete, HcFciGetTempFile, &Cab, State);
    if (Fci == nullptr)
        return E_FAIL;

    for (const HC_PACK_GROUP& Group : State->Groups)
    {
        for (const HC_PACK_PART& Part : Group.Parts)
        {
            if (!HcPackPartName('S', Group.Tag, Part.Shader, Name, sizeof(Name)) ||
                !Api->FciAddFile(Fci, Name, Name, FALSE, HcFciNextCabinet, HcFciStatus, HcFciGetOpenInfo,
                                 TCOMPfromLZXWindow(21)))
            {
                return E_FAIL;
            }
        }
    }

    Api->FciFlushCabinet(Fci, FALSE, HcFciNextCabinet, HcFciStatus);
    Api->FciDestroy(Fci);

    if (State->Cabinet == nullptr)
        return E_FAIL;

    Length = State->Cabinet->Length();
    if (Length > MAXUINT - HC_PACK_HEADER_SIZE)
        return E_FAIL;

    hr = HcBlob::Create((SIZE_T)Length + HC_PACK_HEADER_SIZE, &Blob);
    if (FAILED(hr))
        return hr;

    *Output = Blob;
    Bytes = static_cast<BYTE*>(Blob->GetBufferPointer());
    ZeroMemory(Bytes, HC_PACK_HEADER_SIZE);
    Bytes[0] = 'B';
    Bytes[1] = 'S';
    Bytes[2] = 'C';
    Bytes[3] = 'D';
    Bytes[4] = 1;
    Bytes[6] = 1;
    memcpy(Bytes + 12, &ShaderCount, sizeof(ShaderCount));
    if (Length != 0)
        memcpy(Bytes + HC_PACK_HEADER_SIZE, State->Cabinet->Bytes(), Length);

    return S_OK;
}

extern "C"
HRESULT
WINAPI
D3DCompressShaders(
    _In_ UINT uNumShaders,
    _In_reads_(uNumShaders) D3D_SHADER_DATA* pShaderData,
    _In_ UINT uFlags,
    _Out_ ID3DBlob** ppCompressedData)
{
    HC_CABINET_API Api;
    HC_PACK_STATE State;
    HRESULT hr;

    if (ppCompressedData == nullptr)
        return E_FAIL;

    *ppCompressedData = nullptr;
    if (uFlags & ~(UINT)D3D_COMPRESS_SHADER_KEEP_ALL_PARTS)
        return E_FAIL;

    hr = HcCabinetLoad(&Api);
    if (FAILED(hr))
        return hr;

    State.NextTemp = 0;
    State.Cabinet = nullptr;

    for (UINT Shader = 0; Shader < uNumShaders && SUCCEEDED(hr); Shader++)
    {
        const BYTE* Bytecode = static_cast<const BYTE*>(pShaderData[Shader].pBytecode);
        SIZE_T Length = pShaderData[Shader].BytecodeLength;
        HcContainer Container;

        hr = Container.Open(Bytecode, Length, FALSE);
        if (FAILED(hr))
            break;

        if (!Container.IsContainer())
        {
            hr = HcPackAddPart(&State, Shader, HC_PACK_WHOLE, (UINT)Length, Bytecode);
            continue;
        }

        for (UINT Index = 0; Index < Container.GetChunkCount() && SUCCEEDED(hr); Index++)
        {
            UINT Tag = Container.GetTag(Index);
            UINT Size = Container.GetSize(Index);
            const BYTE* Data = Container.GetData(Index);

            if ((uFlags & D3D_COMPRESS_SHADER_KEEP_ALL_PARTS) || !HcPackIsDroppedPart(Tag, Size, Data))
                hr = HcPackAddPart(&State, Shader, Tag, Size, Data);
        }
    }

    if (SUCCEEDED(hr))
        hr = HcPackWrite(&Api, &State, uNumShaders, ppCompressedData);

    delete State.Cabinet;
    HcCabinetUnload(&Api);
    return SUCCEEDED(hr) ? S_OK : hr;
}

/* Decompression side */

struct HC_UNPACK_STATE
{
    const BYTE* Data;
    UINT Size;
    UINT Count;
    UINT Start;
    const UINT* Indices;
    ID3DBlob** Shaders;
    UINT Total;

    /* Extracted files, kept together per shader */
    std::vector<HcCabFile*> Files;
};

static INT_PTR
DIAMONDAPI
HcFdiOpen(
    _In_z_ LPSTR Name,
    _In_ int Flags,
    _In_ int Mode)
{
    HC_UNPACK_STATE* State = nullptr;
    HcCabFile* File;

    /* The cabinet name carries the address of the unpack state */
    if (Name[0] == 'D')
        State = reinterpret_cast<HC_UNPACK_STATE*>((UINT_PTR)_strtoui64(Name + 1, nullptr, 16));

    File = HcCabFileCreate(Name, Flags, nullptr);
    if (File == nullptr)
        return -1;

    if (State != nullptr && File->ReadOnly)
        File->Attach(State->Data, State->Size);

    return (INT_PTR)File;
}

static UINT
DIAMONDAPI
HcFdiRead(
    _In_ INT_PTR Handle,
    _Out_writes_bytes_(Count) void* Buffer,
    _In_ UINT Count)
{
    return HcCabFileRead(reinterpret_cast<HcCabFile*>(Handle), Buffer, Count);
}

static UINT
DIAMONDAPI
HcFdiWrite(
    _In_ INT_PTR Handle,
    _In_reads_bytes_(Count) void* Buffer,
    _In_ UINT Count)
{
    int Error;

    return HcCabFileWrite(reinterpret_cast<HcCabFile*>(Handle), Buffer, Count, &Error);
}

static int
DIAMONDAPI
HcFdiClose(
    _In_ INT_PTR Handle)
{
    delete reinterpret_cast<HcCabFile*>(Handle);
    return 0;
}

static LONG
DIAMONDAPI
HcFdiSeek(
    _In_ INT_PTR Handle,
    _In_ LONG Distance,
    _In_ int Origin)
{
    int Error;

    return HcCabFileSeek(reinterpret_cast<HcCabFile*>(Handle), Distance, Origin, &Error);
}

static INT_PTR
HcUnpackBeginFile(
    _Inout_ HC_UNPACK_STATE* State,
    _In_z_ const char* Name)
{
    ID3DBlob** Slot = nullptr;
    HcCabFile* File;
    UINT Tag;
    UINT Shader;

    Shader = HcPackParseName(Name, &Tag);
    if (Shader >= State->Total)
        State->Total = Shader + 1;

    if (State->Indices != nullptr)
    {
        for (UINT Index = 0; Index < State->Count; Index++)
        {
            if (State->Indices[Index] == Shader)
            {
                Slot = &State->Shaders[Index];
                break;
            }
        }
    }
    else if (Shader >= State->Start && Shader - State->Start < State->Count)
    {
        Slot = &State->Shaders[Shader - State->Start];
    }

    /* Zero tells FDI to skip shaders the caller did not ask for */
    if (Slot == nullptr)
        return 0;

    File = HcCabFileCreate(Name, _O_RDWR | _O_BINARY, nullptr);
    if (File == nullptr)
        return -1;

    File->Slot = Slot;
    File->Shader = Shader;
    File->Tag = Tag;
    return (INT_PTR)File;
}

static INT_PTR
HcUnpackEndFile(
    _Inout_ HC_UNPACK_STATE* State,
    _In_ HcCabFile* File)
{
    SIZE_T Slot;

    /* A new part goes in front of the parts already seen for its shader */
    for (Slot = 0; Slot < State->Files.size(); Slot++)
    {
        if (State->Files[Slot]->Shader == File->Shader)
            break;
    }

    State->Files.insert(State->Files.begin() + Slot, File);
    return TRUE;
}

static INT_PTR
DIAMONDAPI
HcFdiNotify(
    _In_ FDINOTIFICATIONTYPE Kind,
    _In_ PFDINOTIFICATION Info)
{
    HC_UNPACK_STATE* State = static_cast<HC_UNPACK_STATE*>(Info->pv);

    switch (Kind)
    {
        case fdintCABINET_INFO:
        case fdintENUMERATE:
            return 0;

        case fdintCOPY_FILE:
            return HcUnpackBeginFile(State, Info->psz1);

        case fdintCLOSE_FILE_INFO:
            return HcUnpackEndFile(State, reinterpret_cast<HcCabFile*>(Info->hf));

        default:
            return -1;
    }
}

/* Turns the parts gathered for one shader into its output blob */
static HRESULT
HcUnpackEmit(
    _In_ ID3DBlob** Slot,
    _Inout_ HcContainerWriter& Writer,
    _In_opt_ const HcCabFile* Whole,
    _In_ BOOL HasCode,
    _In_ BOOL HasInput,
    _In_ BOOL HasOutput)
{
    if (Slot == nullptr)
        return S_OK;

    if (Whole != nullptr)
        return HcCreateBlobFrom(Whole->Bytes(), Whole->Length(), Slot);

    /* Code without signatures gets the empty ones back */
    if (HasCode && !HasInput && FAILED(Writer.Add(HC_TAG_ISGN, HcEmptySignature, sizeof(HcEmptySignature))))
        return E_FAIL;
    if (HasCode && !HasOutput && FAILED(Writer.Add(HC_TAG_OSGN, HcEmptySignature, sizeof(HcEmptySignature))))
        return E_FAIL;

    return Writer.ToBlob(HcHashRetailData, Slot);
}

static HRESULT
HcUnpackBuild(
    _Inout_ HC_UNPACK_STATE* State)
{
    ID3DBlob** Current = nullptr;
    HcContainerWriter* Writer;
    const HcCabFile* Whole = nullptr;
    BOOL HasCode = FALSE;
    BOOL HasInput = FALSE;
    BOOL HasOutput = FALSE;
    HRESULT hr = S_OK;

    Writer = new (std::nothrow) HcContainerWriter();
    if (Writer == nullptr)
        return E_OUTOFMEMORY;

    for (const HcCabFile* File : State->Files)
    {
        if (File->Slot == Current)
        {
            if (Whole != nullptr)
            {
                hr = E_FAIL;
                break;
            }
        }
        else
        {
            hr = HcUnpackEmit(Current, *Writer, Whole, HasCode, HasInput, HasOutput);
            if (FAILED(hr))
                break;

            delete Writer;
            Writer = new (std::nothrow) HcContainerWriter();
            if (Writer == nullptr)
                return E_OUTOFMEMORY;

            Current = File->Slot;
            Whole = nullptr;
            HasCode = FALSE;
            HasInput = FALSE;
            HasOutput = FALSE;
        }

        switch (File->Tag)
        {
            case HC_PACK_WHOLE:
                Whole = File;
                continue;

            case HC_TAG_ISGN:
                HasInput = TRUE;
                break;

            case HC_TAG_OSGN:
            case HC_TAG_OSG5:
                HasOutput = TRUE;
                break;

            case HC_TAG_SHDR:
            case HC_TAG_SHEX:
                HasCode = TRUE;
                break;
        }

        hr = Writer->Add(File->Tag, File->Bytes(), File->Length());
        if (FAILED(hr))
            break;
    }

    if (SUCCEEDED(hr))
        hr = HcUnpackEmit(Current, *Writer, Whole, HasCode, HasInput, HasOutput);

    delete Writer;
    return hr;
}

extern "C"
HRESULT
WINAPI
D3DDecompressShaders(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT uNumShaders,
    _In_ UINT uStartIndex,
    _In_reads_opt_(uNumShaders) UINT* pIndices,
    _In_ UINT uFlags,
    _Out_writes_(uNumShaders) ID3DBlob** ppShaders,
    _Out_opt_ UINT* pTotalShaders)
{
    const BYTE* Header = static_cast<const BYTE*>(pSrcData);
    HC_CABINET_API Api;
    HC_UNPACK_STATE State;
    ERF Erf;
    HFDI Fdi;
    char Name[32];
    HRESULT hr;

    if (Header == nullptr || SrcDataSize > 0x7FFFFFFF || ppShaders == nullptr || uFlags != 0 ||
        SrcDataSize < HC_PACK_HEADER_SIZE || HcReadUint(Header) != HC_PACK_TAG ||
        HcReadUshort(Header + 4) != 1 || HcReadUshort(Header + 6) != 1 || HcReadUint(Header + 8) != 0)
    {
        return E_FAIL;
    }

    for (UINT Offset = 16; Offset < HC_PACK_HEADER_SIZE; Offset += 4)
    {
        if (HcReadUint(Header + Offset) != 0)
            return E_FAIL;
    }

    State.Data = Header + HC_PACK_HEADER_SIZE;
    State.Size = (UINT)SrcDataSize - HC_PACK_HEADER_SIZE;
    State.Count = uNumShaders;
    State.Start = uStartIndex;
    State.Indices = pIndices;
    State.Shaders = ppShaders;
    State.Total = 0;

    hr = HcCabinetLoad(&Api);
    if (FAILED(hr))
        return hr;

    ZeroMemory(ppShaders, sizeof(*ppShaders) * uNumShaders);
    ZeroMemory(&Erf, sizeof(Erf));

    Fdi = Api.FdiCreate(HcCabAlloc, HcCabFree, HcFdiOpen, HcFdiRead, HcFdiWrite, HcFdiClose, HcFdiSeek,
                        cpuUNKNOWN, &Erf);
    if (Fdi == nullptr)
    {
        hr = E_OUTOFMEMORY;
    }
    else
    {
        sprintf_s(Name, sizeof(Name), "D%IX", (UINT_PTR)&State);
        hr = Api.FdiCopy(Fdi, Name, const_cast<char*>(""), 0, HcFdiNotify, nullptr, &State) ? S_OK : E_FAIL;
        Api.FdiDestroy(Fdi);

        if (SUCCEEDED(hr))
            hr = HcUnpackBuild(&State);
    }

    if (FAILED(hr))
    {
        for (UINT Index = 0; Index < uNumShaders; Index++)
        {
            if (ppShaders[Index] != nullptr)
            {
                ppShaders[Index]->Release();
                ppShaders[Index] = nullptr;
            }
        }
    }
    else if (pTotalShaders != nullptr)
    {
        *pTotalShaders = State.Total;
    }

    for (HcCabFile* File : State.Files)
        delete File;

    HcCabinetUnload(&Api);
    return hr;
}
