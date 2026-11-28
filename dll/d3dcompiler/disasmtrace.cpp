/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DDisassemble11Trace
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "disasm.hpp"
#include "disasmpdb.hpp"

#include <d3d11shadertracing.h>

/* Flags a trace listing accepts; default values and instruction only listings are not offered */
#define HC_TRACE_ALLOWED_FLAGS (D3D_DISASM_ENABLE_COLOR_CODE | D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING | \
                                D3D_DISASM_ENABLE_INSTRUCTION_CYCLE | D3D_DISASM_DISABLE_DEBUG_INFO | \
                                D3D_DISASM_ENABLE_INSTRUCTION_OFFSET | D3D_DISASM_PRINT_HEX_LITERALS)

#define HC_DOUBLE_EXPONENT 0x7FF0000000000000ull
#define HC_DOUBLE_SIGN 0x8000000000000000ull

/* Executable instructions in the order the trace numbers them */
struct HC_TRACE_PROGRAM
{
    std::vector<HC_SM4_INSTRUCTION> Code;
    std::vector<UINT> Offsets;
};

static BOOL
HcTraceHexForced(VOID)
{
    char* Value = nullptr;
    size_t Length = 0;
    BOOL Set;

    Set = _dupenv_s(&Value, &Length, "D3DCOMPILER_DISASSEMBLY_FORCE_HEX_LITERALS") == 0 && Value != nullptr;
    free(Value);
    return Set;
}

static VOID
HcPrintTraceDouble(
    _Inout_ HcDisasmText* Out,
    _In_ UINT64 Bits)
{
    double Value;

    if (Out->HexLiterals)
    {
        Out->Printf("0x%016I64xUI64", Bits);
        return;
    }

    if ((Bits & HC_DOUBLE_EXPONENT) == HC_DOUBLE_EXPONENT)
    {
        if (Bits == HC_DOUBLE_EXPONENT)
            Out->Printf("+#INF");
        else if (Bits == (HC_DOUBLE_EXPONENT | HC_DOUBLE_SIGN))
            Out->Printf("-#INF");
        else
            Out->Printf("#NaN");
        return;
    }

    memcpy(&Value, &Bits, sizeof(Value));
    Out->Printf("%.14fl", Value);
}

/* Finds the register the step recorded for an operand, or for its Nth relative index */
static HRESULT
HcFindTracedRegister(
    _In_ const HC_TRACE_CURSOR* Cursor,
    _In_ UINT Slot,
    _In_ UINT RelativeSlot,
    _Out_ D3D11_TRACE_VALUE* Value)
{
    D3D11_TRACE_REGISTER Register;
    UINT Skip = RelativeSlot;
    HRESULT hr;

    /* Writes never describe relative indices */
    if (RelativeSlot == MAXUINT)
    {
        for (UINT Index = 0; Index < Cursor->Step->NumRegistersWritten; Index++)
        {
            hr = Cursor->Trace->GetWrittenRegister(Cursor->StepIndex, Index, &Register, Value);
            if (FAILED(hr))
                return hr;
            if (Register.OperandIndex == Slot)
                return S_OK;
        }
    }

    for (UINT Index = 0; Index < Cursor->Step->NumRegistersRead; Index++)
    {
        hr = Cursor->Trace->GetReadRegister(Cursor->StepIndex, Index, &Register, Value);
        if (FAILED(hr))
            return hr;
        if (Register.OperandIndex != Slot)
            continue;

        if (Register.Flags & D3D11_TRACE_REGISTER_FLAGS_RELATIVE_INDEXING)
        {
            if (Skip == 0)
                return S_OK;
            if (Skip != MAXUINT)
                Skip--;
        }
        else if (Skip == MAXUINT)
        {
            return S_OK;
        }
    }

    return E_FAIL;
}

VOID
HcPrintTraceValue(
    _Inout_ HcDisasmText* Out,
    _In_ const HC_SM4_OPERAND* Operand,
    _In_ UINT Slot,
    _In_ UINT RelativeSlot,
    _In_ BOOL Double)
{
    D3D11_TRACE_VALUE Value = {};
    BOOL Swizzled = RelativeSlot == MAXUINT && Operand->Selection == D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE;
    BOOL First = TRUE;

    if (FAILED(HcFindTracedRegister(Out->Trace, Slot, RelativeSlot, &Value)))
        return;

    Out->SetColor(HcColorLiteral);
    Out->Printf("=");
    for (UINT Lane = 0; Lane < 4; Lane++)
    {
        UINT Component = Swizzled ? Operand->Swizzle[Lane] : Lane;

        if (!(Value.ValidMask & (1 << Component)))
            continue;

        if (!First)
            Out->Printf(",");
        First = FALSE;

        /* A double takes an even component and the one after it */
        if (Double && (Component == 0 || Component == 2) && (Value.ValidMask & (1 << (Component + 1))))
        {
            HcPrintTraceDouble(Out, Value.Bits[Component] | ((UINT64)Value.Bits[Component + 1] << 32));
            Lane++;
        }
        else
        {
            HcPrintLooseLiteral(Out, Value.Bits[Component]);
        }
    }
    Out->UnsetColor();
}

/* Decodes the program and keeps the executable instructions with their byte offsets */
static HRESULT
HcLoadTraceProgram(
    _In_ const HC_DISASM_JOB* Job,
    _Out_ HC_TRACE_PROGRAM* Program)
{
    HcSm4Reader Reader;
    HC_SM4_INSTRUCTION Instruction;
    HRESULT hr;

    hr = Reader.Open(Job->Code, Job->CodeSize);
    if (FAILED(hr))
        return hr;

    while (!Reader.AtEnd())
    {
        UINT Offset = Reader.GetOffset();

        hr = Reader.Next(&Instruction);
        if (FAILED(hr))
            return hr;

        if (HcSm4IsExecutable(&Instruction, nullptr))
        {
            Program->Code.push_back(Instruction);
            Program->Offsets.push_back(Offset);
        }
    }

    return S_OK;
}

/* Opens the container the way the plain disassembler does, debug database included */
static HRESULT
HcOpenTraceJob(
    _In_reads_bytes_(Size) const void* Data,
    _In_ SIZE_T Size,
    _Inout_ HC_DISASM_JOB* Job)
{
    const BYTE* Debug;
    const BYTE* Code;
    UINT DebugSize;
    UINT CodeSize;
    UINT Version;
    HRESULT hr;

    hr = Job->Container.Open(Data, Size, FALSE);
    if (FAILED(hr))
        return hr;
    if (!Job->Container.IsContainer() || Job->Container.Find(HC_TAG_FX10) != MAXUINT)
        return E_FAIL;
    if (!Job->Container.Lookup(HC_TAG_SHEX, &Code, &CodeSize) && !Job->Container.Lookup(HC_TAG_SHDR, &Code, &CodeSize))
        return E_FAIL;

    Job->IsContainer = TRUE;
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

    Version = CodeSize >= 4 ? HcReadUint(Code) : 0;
    Job->Code = Code;
    Job->CodeSize = (UINT)(Job->Container.GetBase() + Job->Container.GetTotalSize() - Code);
    /* Register names stay lower case for shader model 5.1 here, so only declarations would see this */
    Job->Sm51 =((Version >> 4) & 0xF) > 5 || (((Version >> 4) & 0xF) == 5 && (Version & 0xF) != 0);
    return S_OK;
}

static HRESULT
HcListTraceSteps(
    _Inout_ HcDisasmText* Out,
    _Inout_ HC_DISASM_JOB* Job,
    _In_ const HC_TRACE_PROGRAM* Program,
    _In_ ID3D11ShaderTrace* Trace,
    _In_ UINT StartStep,
    _In_ UINT NumSteps)
{
    D3D11_TRACE_STATS* Stats;
    HC_TRACE_CURSOR Cursor;
    D3D11_TRACE_STEP Step;
    UINT Last = StartStep + NumSteps;
    HRESULT hr;

    Stats = new (std::nothrow) D3D11_TRACE_STATS();
    if (Stats == nullptr)
        return E_OUTOFMEMORY;

    hr = Trace->GetTraceStats(Stats);
    if (SUCCEEDED(hr))
        Out->Printf("// Trace has %u steps (some may be inactive)\n\n", Stats->NumTraceSteps);
    delete Stats;
    if (FAILED(hr))
        return hr;

    Cursor.Trace = Trace;
    Cursor.Step = &Step;
    Out->Trace = &Cursor;

    /* The range wraps like a 32 bit sum, and steps past the end are left for the trace to reject */
    for (UINT Index = StartStep; Index < Last; Index++)
    {
        Step = D3D11_TRACE_STEP();
        hr = Trace->GetStep(Index, &Step);
        if (FAILED(hr))
            break;
        if (!Step.InstructionActive)
            continue;

        if (Step.ID >= Program->Code.size())
        {
            Out->Printf("%4u: Illegal instruction index\n", Step.ID);
            continue;
        }

        /* Every step is listed on its own, so no state carries over from the previous one */
        Cursor.StepIndex = Index;
        Cursor.Cycle = Step.CurrentGlobalCycle;
        Job->Indent = 0;
        Job->LastFile = MAXUINT;
        Job->LastLine = MAXUINT;
        Job->BlockLine = MAXUINT;
        /* Only the offset flag positions the step; source lines are then searched up to the end of the code */
        Job->StartPosition = Out->Offsets ? Program->Offsets[Step.ID] : 0;
        Job->FinishPosition = Out->Offsets ? MAXUINT : 0;

        hr = HcPrintInstruction(Out, Job, &Program->Code[Step.ID], Step.ID);
        if (FAILED(hr))
            break;
    }

    Out->Trace = nullptr;
    return hr;
}

extern "C"
HRESULT
WINAPI
D3DDisassemble11Trace(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_ ID3D11ShaderTrace* pTrace,
    _In_ UINT StartStep,
    _In_ UINT NumSteps,
    _In_ UINT Flags,
    _Out_ ID3DBlob** ppDisassembly)
{
    HC_TRACE_PROGRAM* Program = nullptr;
    HC_DISASM_JOB* Job = nullptr;
    HcDisasmText Out;
    HRESULT Created;
    HRESULT hr;

    if (pSrcData == nullptr || SrcDataSize > MAXUINT)
        return HC_E_INVALIDCALL;
    if (ppDisassembly == nullptr || (Flags & ~HC_TRACE_ALLOWED_FLAGS) != 0)
        return HC_E_INVALIDCALL;

    *ppDisassembly = nullptr;
    if (SrcDataSize == 0)
        return E_INVALIDARG;

    Out.Html = (Flags & D3D_DISASM_ENABLE_COLOR_CODE) != 0;
    Out.Numbering = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING) != 0;
    Out.Cycles = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_CYCLE) != 0;
    Out.Offsets = (Flags & D3D_DISASM_ENABLE_INSTRUCTION_OFFSET) != 0;
    Out.NoDebugInfo = (Flags & D3D_DISASM_DISABLE_DEBUG_INFO) != 0;
    Out.HexLiterals = HcTraceHexForced() || (Flags & D3D_DISASM_PRINT_HEX_LITERALS) != 0;

    if (Out.Html)
    {
        Out.Printf("<pre>");
        Out.Printf("<body bgcolor=\"#000000\">");
    }

    Job = new (std::nothrow) HC_DISASM_JOB();
    Program = new (std::nothrow) HC_TRACE_PROGRAM();
    if (Job == nullptr || Program == nullptr)
    {
        hr = E_OUTOFMEMORY;
        goto Exit;
    }

    hr = HcOpenTraceJob(pSrcData, SrcDataSize, Job);
    if (FAILED(hr))
        goto Exit;

    hr = HcLoadTraceProgram(Job, Program);
    if (FAILED(hr))
        goto Exit;

    if (pTrace == nullptr)
    {
        hr = HC_E_INVALIDCALL;
        goto Exit;
    }

    hr = HcListTraceSteps(&Out, Job, Program, pTrace, StartStep, NumSteps);
    if (FAILED(hr))
        goto Exit;

    /* A success code from the last trace call is passed through */
    Created = HcCreateBlobFrom(Out.GetText().c_str(), Out.GetText().size() + 1, ppDisassembly);
    if (FAILED(Created))
        hr = Created;

Exit:
    delete Program;
    delete Job;
    return hr;
}
