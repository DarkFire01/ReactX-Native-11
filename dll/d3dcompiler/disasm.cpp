/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DDisassemble, D3DDisassembleRegion and D3DGetTraceInstructionOffsets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"
#include "disasmpdb.hpp"

/* Flags D3DDisassemble accepts; instruction cycle counts only come with a trace */
#define HC_DISASM_ALLOWED_FLAGS 0xF7u

/* Effects compiled without a container start with this tag */
#define HC_RAW_EFFECT_TAG 0xFEFF1001u

static BOOL
HcIsRawEffect(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size)
{
    return Size >= 0x60 && HcReadUint(Data) == HC_RAW_EFFECT_TAG;
}

/* The environment can force hex literals for every listing */
static BOOL
HcHexLiteralsForced(VOID)
{
    char* Value = nullptr;
    size_t Length = 0;
    BOOL Set;

    Set = _dupenv_s(&Value, &Length, "D3DCOMPILER_DISASSEMBLY_FORCE_HEX_LITERALS") == 0 && Value != nullptr;
    free(Value);
    return Set;
}

static HRESULT
HcDisassembleShader(
    _Inout_ HcDisasmText* Out,
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size,
    _In_opt_z_ const char* Comments,
    _In_ SIZE_T StartOffset,
    _In_ SIZE_T InstructionLimit,
    _Out_opt_ SIZE_T* FinishOffset,
    _In_opt_ const HC_SHADER_SUMMARY* Function)
{
    HC_DISASM_JOB* Job;
    BOOL RegionRequested = StartOffset != 0 || InstructionLimit != 0xFFFFFFFF || FinishOffset != nullptr;
    BOOL EffectAllowed = !RegionRequested && !Out->InstructionOnly;
    HRESULT hr;

    if (StartOffset >= Size)
        return E_INVALIDARG;

    Job = new (std::nothrow) HC_DISASM_JOB();
    if (Job == nullptr)
        return E_OUTOFMEMORY;

    hr = Job->Container.Open(Data, Size, FALSE);
    if (FAILED(hr))
        goto Exit;

    Job->Comments = Comments;
    Job->StartOffset = StartOffset;
    Job->InstructionLimit = InstructionLimit;

    if (!Job->Container.IsContainer() || Job->Container.Find(HC_TAG_FX10) != MAXUINT)
    {
        if (Job->Container.IsContainer() || HcIsRawEffect(Data, Size))
        {
            /* Effect listings are not supported */
            hr = EffectAllowed ? E_NOTIMPL : E_INVALIDARG;
            goto Exit;
        }

        if (RegionRequested)
        {
            hr = E_INVALIDARG;
            goto Exit;
        }

        hr = HcDisassembleSm2(Out, Comments, TRUE, Data, Size);
    }
    else
    {
        const BYTE* Code;
        UINT CodeSize;

        const BYTE* Debug;
        UINT DebugSize;

        Job->IsContainer = TRUE;
        Job->DebugHash = Job->Container.GetHashRoutine() == HcHashDebugData;

        /* A database that does not parse simply contributes nothing */
        if (Job->Container.Lookup(HC_TAG_SPDB, &Debug, &DebugSize))
        {
            Job->HasPdbChunk = TRUE;
            Job->Pdb = new (std::nothrow) HcShaderPdb();
            if (Job->Pdb != nullptr && FAILED(Job->Pdb->Open(Debug, DebugSize)))
            {
                delete Job->Pdb;
                Job->Pdb = nullptr;
            }
        }
        if (Function != nullptr)
        {
            Job->Summary = *Function;
            Job->HaveSummary = TRUE;
        }
        else
        {
            Job->HaveSummary = SUCCEEDED(HcSummarizeShader(Job->Container, &Job->Summary));
        }

        if (Job->Container.Lookup(HC_TAG_SHEX, &Code, &CodeSize) || Job->Container.Lookup(HC_TAG_SHDR, &Code, &CodeSize))
        {
            UINT Version = CodeSize >= 4 ? HcReadUint(Code) : 0;
            UINT Major = (Version >> 4) & 0xF;
            UINT Minor = Version & 0xF;

            Job->Code = Code;
            /* Like the system disassembler, code may run on past its chunk into the rest of the container */
            Job->CodeSize = (UINT)(Job->Container.GetBase() + Job->Container.GetTotalSize() - Code);
            Job->Sm51 = Major > 5 || (Major == 5 && Minor != 0);
        }
        Out->RangeRegisters = Job->Sm51;

        hr = HcDisassembleSm4(Out, Job);
        if (FinishOffset != nullptr)
            *FinishOffset = Job->FinishPosition;
    }

    if (Out->Html)
        Out->Printf("</pre>");

Exit:
    delete Job;
    return hr;
}

/* A library function as listed by the LIBH chunk */
struct HC_LIBRARY_FUNCTION
{
    const char* Name;
    const BYTE* Blob;
    UINT Size;
};

static BOOL
HcHasLibraryHeader(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size)
{
    UINT Count = HcReadUint(Data + 28);

    for (UINT Index = 0; Index < Count; Index++)
    {
        if (HcReadUint(Data + HcReadUint(Data + 32 + 4 * Index)) == HC_TAG_LIBH)
            return TRUE;
    }

    UNREFERENCED_PARAMETER(Size);
    return FALSE;
}

/* Finds a NUL inside [Text, End); FALSE when the string runs off the end */
static BOOL
HcTerminatedBefore(
    _In_ const BYTE* Text,
    _In_ const BYTE* End)
{
    for (const BYTE* Scan = Text; Scan < End; Scan++)
    {
        if (*Scan == 0)
            return TRUE;
    }

    return FALSE;
}

/* Pairs the LIBH function table with the LIBF chunks, in order */
static HRESULT
HcReadLibrary(
    _In_ const HcContainer& Library,
    _Out_ const char** Creator,
    _Out_ UINT* Flags,
    _Out_ std::vector<HC_LIBRARY_FUNCTION>* Functions)
{
    const BYTE* Header;
    const BYTE* End;
    const BYTE* Table;
    UINT Size;
    UINT Count;
    UINT Matched = 0;

    Functions->clear();
    if (!Library.Lookup(HC_TAG_LIBH, &Header, &Size) || Size < 20)
        return E_FAIL;

    End = Header + Size;
    Count = HcReadUint(Header + 12);
    Table = Header + HcReadUint(Header + 16);
    if (Table > End || Table + 8ull * Count > End || Table + 8ull * Count < Table)
        return E_FAIL;
    if (!HcTerminatedBefore(Header + HcReadUint(Header + 4), End))
        return E_FAIL;

    Functions->resize(Count);
    for (UINT Chunk = 0; Chunk < Library.GetChunkCount(); Chunk++)
    {
        if (Library.GetTag(Chunk) != HC_TAG_LIBF)
            continue;

        if (Matched < Count)
        {
            const BYTE* Name = Header + HcReadUint(Table + 8 * Matched + 4);

            if (!HcTerminatedBefore(Name, End))
                return E_FAIL;

            (*Functions)[Matched].Name = reinterpret_cast<const char*>(Name);
            (*Functions)[Matched].Blob = Library.GetData(Chunk);
            (*Functions)[Matched].Size = Library.GetSize(Chunk);
        }
        Matched++;
    }

    if (Matched != Count)
        return E_FAIL;

    *Creator = HcReadUint(Header + 4) != 0 ? reinterpret_cast<const char*>(Header + HcReadUint(Header + 4)) : "Unknown creator";
    *Flags = HcReadUint(Header + 8);
    return S_OK;
}

static HRESULT
HcDisassembleLibrary(
    _Inout_ HcDisasmText* Out,
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ SIZE_T Size,
    _In_opt_z_ const char* Comments,
    _In_ SIZE_T StartOffset,
    _In_ SIZE_T InstructionLimit,
    _Out_opt_ SIZE_T* FinishOffset)
{
    std::vector<HC_LIBRARY_FUNCTION> Functions;
    std::vector<HC_SHADER_SUMMARY> Summaries;
    HcContainer Library;
    const char* Creator;
    UINT Flags;
    HRESULT hr;

    hr = Library.Open(Data, Size, FALSE);
    if (FAILED(hr))
        return hr;
    if (!Library.IsContainer() || Size < 32)
        return HC_E_INVALIDCALL;

    hr = HcReadLibrary(Library, &Creator, &Flags, &Functions);
    if (FAILED(hr))
        return hr;

    /* Every function has to reflect before anything is printed */
    Summaries.resize(Functions.size());
    for (UINT Index = 0; Index < Functions.size(); Index++)
    {
        HcContainer Function;

        if (!HcCheckContainerLayout(Functions[Index].Blob, Functions[Index].Size))
            return E_INVALIDARG;

        Function.Open(Functions[Index].Blob, Functions[Index].Size, FALSE);
        if (!Function.IsContainer())
            return E_INVALIDARG;

        hr = HcSummarizeFunction(Function, Data + Size, &Summaries[Index]);
        if (FAILED(hr))
            return E_INVALIDARG;
    }

    Out->SetColor(HcColorComment);
    Out->Printf("//\n// Library:  flags %x, %u functions:\n", Flags, (UINT)Functions.size());
    for (UINT Index = 0; Index < Functions.size(); Index++)
        Out->Printf("// %3u  %s\n", Index, Functions[Index].Name);
    Out->Printf("//\n// Created by:  %s\n//\n", Creator);
    Out->UnsetColor();

    for (UINT Index = 0; Index < Functions.size(); Index++)
    {
        hr = HcDisassembleShader(Out, Functions[Index].Blob, Functions[Index].Size, Comments, StartOffset, InstructionLimit,
                                 FinishOffset, &Summaries[Index]);
        if (FAILED(hr))
            return hr;
    }

    return S_OK;
}

static HRESULT
HcDisassemble(
    _In_reads_bytes_(Size) LPCVOID Data,
    _In_ SIZE_T Size,
    _In_ UINT Flags,
    _In_opt_z_ LPCSTR Comments,
    _In_ SIZE_T StartOffset,
    _In_ SIZE_T InstructionLimit,
    _Out_opt_ SIZE_T* FinishOffset,
    _Out_ ID3DBlob** Disassembly)
{
    HcDisasmText Out;
    HRESULT hr;

    if (Disassembly == nullptr)
        return HC_E_INVALIDCALL;

    *Disassembly = nullptr;
    if (Data == nullptr || Size > MAXUINT || (Flags & ~HC_DISASM_ALLOWED_FLAGS) != 0)
        return HC_E_INVALIDCALL;

    Out.Html = (Flags & D3D_DISASM_ENABLE_COLOR_CODE) != 0;
    Out.DefaultValues = (Flags & D3D_DISASM_ENABLE_DEFAULT_VALUE_PRINTS) != 0;
    Out.Numbering = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING) != 0;
    Out.Cycles = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_CYCLE) != 0;
    Out.Offsets = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_OFFSET) != 0;
    Out.NoDebugInfo = (Flags & D3D_DISASM_DISABLE_DEBUG_INFO) != 0;
    Out.InstructionOnly = (Flags & D3D_DISASM_INSTRUCTION_ONLY) != 0;
    Out.HexLiterals = HcHexLiteralsForced() || (Flags & D3D_DISASM_PRINT_HEX_LITERALS) != 0;

    if (Out.Html)
    {
        Out.Printf("<pre>");
        Out.Printf("<body bgcolor=\"#000000\">");
    }

    if (HcCheckContainerLayout(static_cast<const BYTE*>(Data), Size) && HcHasLibraryHeader(static_cast<const BYTE*>(Data), Size))
        hr = HcDisassembleLibrary(&Out, static_cast<const BYTE*>(Data), Size, Comments, StartOffset, InstructionLimit, FinishOffset);
    else
        hr = HcDisassembleShader(&Out, static_cast<const BYTE*>(Data), Size, Comments, StartOffset, InstructionLimit, FinishOffset, nullptr);

    if (FAILED(hr))
        return hr;

    return HcCreateBlobFrom(Out.GetText().c_str(), Out.GetText().size() + 1, Disassembly);
}

extern "C"
HRESULT
WINAPI
D3DDisassemble(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_opt_ LPCSTR szComments,
    _Out_ ID3DBlob** ppDisassembly)
{
    return HcDisassemble(pSrcData, SrcDataSize, Flags, szComments, 0, 0xFFFFFFFF, nullptr, ppDisassembly);
}

extern "C"
HRESULT
WINAPI
D3DDisassembleRegion(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_opt_ LPCSTR szComments,
    _In_ SIZE_T StartByteOffset,
    _In_ SIZE_T NumInsts,
    _Out_opt_ SIZE_T* pFinishByteOffset,
    _Out_ ID3DBlob** ppDisassembly)
{
    return HcDisassemble(pSrcData, SrcDataSize, Flags, szComments, StartByteOffset, NumInsts, pFinishByteOffset, ppDisassembly);
}

extern "C"
HRESULT
WINAPI
D3DGetTraceInstructionOffsets(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ UINT Flags,
    _In_ SIZE_T StartInstIndex,
    _In_ SIZE_T NumInsts,
    _Out_writes_to_opt_(NumInsts, min(NumInsts, *pTotalInsts)) SIZE_T* pOffsets,
    _Out_opt_ SIZE_T* pTotalInsts)
{
    HcContainer Container;
    HcSm4Reader Reader;
    HC_SM4_INSTRUCTION Instruction;
    const BYTE* Code;
    UINT CodeSize;
    UINT Index = 0;
    HRESULT hr;

    if ((Flags & ~D3D_GET_INST_OFFSETS_INCLUDE_NON_EXECUTABLE) != 0)
        return E_INVALIDARG;

    hr = Container.Open(pSrcData, SrcDataSize, TRUE);
    if (FAILED(hr))
        return hr;
    if (Container.Find(HC_TAG_FX10) != MAXUINT)
        return E_INVALIDARG;
    if (!Container.Lookup(HC_TAG_SHEX, &Code, &CodeSize) && !Container.Lookup(HC_TAG_SHDR, &Code, &CodeSize))
        return E_FAIL;

    hr = Reader.Open(Code, (UINT)(Container.GetBase() + Container.GetTotalSize() - Code));
    if (FAILED(hr))
        return hr;

    while (!Reader.AtEnd())
    {
        UINT Offset = Reader.GetOffset();

        hr = Reader.Next(&Instruction);
        if (FAILED(hr))
            return hr;

        if ((Flags & D3D_GET_INST_OFFSETS_INCLUDE_NON_EXECUTABLE) || HcSm4IsExecutable(&Instruction, nullptr))
        {
            if (pOffsets != nullptr && Index >= StartInstIndex && Index - StartInstIndex < NumInsts)
                *pOffsets++ = Offset;
            Index++;
        }
    }

    if (pTotalInsts != nullptr)
        *pTotalInsts = Index;
    return S_OK;
}
