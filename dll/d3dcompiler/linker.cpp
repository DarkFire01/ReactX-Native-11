/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DCreateLinker, the linker object and compute shader slot remapping
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "diag.hpp"
#include "linker.hpp"

#define HC_LINKER "ID3D11Linker::"

/* Register ranges a compute shader declaration may name before remapping */
#define HC_LINK_SHADER_RESOURCES 128
#define HC_LINK_SHADER_UAVS 64

/* Real UAV slots past this one need the 64 UAV feature */
#define HC_LINK_BASIC_UAVS 8

/* UAV declaration flag for rasterizer ordered views */
#define HC_LINK_ORDERED_ACCESS 0x00020000

class HcLinkerLock
{
public:
    HcLinkerLock(
        _Inout_ CRITICAL_SECTION* Section)
        : Held(Section)
    {
        EnterCriticalSection(Held);
    }

    ~HcLinkerLock(VOID)
    {
        LeaveCriticalSection(Held);
    }

private:
    CRITICAL_SECTION* Held;
};

/* Signature rules, one entry per semantic a target knows about */
static const HC_LINK_SEMANTIC HcSemVertexId = { "SV_VertexID", D3D_NAME_VERTEX_ID, 6, 4, 0, FALSE, 0, 0, 0, 1, TRUE, FALSE, TRUE,
                                                D3D_REGISTER_COMPONENT_UINT32, FALSE, 1, 1, 0xFF, 0x63, D3D_INTERPOLATION_UNDEFINED,
                                                D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemInstanceId = { "SV_InstanceID", D3D_NAME_INSTANCE_ID, 8, 4, 0, FALSE, 0, 0, 0, 1, TRUE, FALSE, TRUE,
                                                  D3D_REGISTER_COMPONENT_UINT32, FALSE, 2, 1, 0xFF, 0x63, D3D_INTERPOLATION_UNDEFINED,
                                                  D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemPosition = { "SV_Position", D3D_NAME_POSITION, 1, 4, 0, FALSE, 0, 0, 4, 4, TRUE, FALSE, TRUE,
                                                D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 3, 1, 2, 0x64, D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE,
                                                D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_CENTROID };
static const HC_LINK_SEMANTIC HcSemCoverageIn = { "SV_Coverage", D3D_NAME_COVERAGE, 0, 5, 0, FALSE, 0, 0, 0, 1, TRUE, TRUE, FALSE,
                                                  D3D_REGISTER_COMPONENT_UINT32, FALSE, 4, 0x23, 0xFF, 0x5F, D3D_INTERPOLATION_CONSTANT,
                                                  D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemCoverageOut = { "SV_Coverage", D3D_NAME_COVERAGE, 0, 4, 1, FALSE, 0, 0, 0, 1, FALSE, TRUE, TRUE,
                                                   D3D_REGISTER_COMPONENT_UINT32, FALSE, 5, 0xFF, 0xF, 0x5F, D3D_INTERPOLATION_UNDEFINED,
                                                   D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemPrimitiveId = { "SV_PrimitiveID", D3D_NAME_PRIMITIVE_ID, 7, 4, 0, FALSE, 0, 0, 0, 1, TRUE, FALSE, TRUE,
                                                   D3D_REGISTER_COMPONENT_UINT32, FALSE, 0, 1, 0xFF, 0x63, D3D_INTERPOLATION_CONSTANT,
                                                   D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemSampleIndex = { "SV_SampleIndex", D3D_NAME_SAMPLE_INDEX, 10, 4, 1, TRUE, 0, 0, 0, 1, TRUE, FALSE, TRUE,
                                                   D3D_REGISTER_COMPONENT_UINT32, FALSE, 7, 1, 0xFF, 0x63, D3D_INTERPOLATION_CONSTANT,
                                                   D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemFrontFace = { "SV_IsFrontFace", D3D_NAME_IS_FRONT_FACE, 9, 4, 0, TRUE, 0, 0, 0, 1, TRUE, FALSE, TRUE,
                                                 D3D_REGISTER_COMPONENT_UINT32, FALSE, 7, 1, 0xFF, 0x63, D3D_INTERPOLATION_CONSTANT,
                                                 D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemArrayIndex = { "SV_RenderTargetArrayIndex", D3D_NAME_RENDER_TARGET_ARRAY_INDEX, 4, 4, 0, FALSE, 0, 0, 0, 1,
                                                  TRUE, FALSE, TRUE, D3D_REGISTER_COMPONENT_UINT32, FALSE, 7, 1, 0xFF, 0x64,
                                                  D3D_INTERPOLATION_CONSTANT, D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemClipDistance = { "SV_ClipDistance", D3D_NAME_CLIP_DISTANCE, 2, 4, 0, FALSE, 0, 0, 0, 4, TRUE, FALSE, TRUE,
                                                    D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 9, 1, 2, 0x64, D3D_INTERPOLATION_LINEAR,
                                                    D3D_INTERPOLATION_LINEAR_CENTROID };
static const HC_LINK_SEMANTIC HcSemCullDistance = { "SV_CullDistance", D3D_NAME_CULL_DISTANCE, 3, 4, 0, FALSE, 0, 0, 0, 4, TRUE, FALSE, TRUE,
                                                    D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 9, 1, 2, 0x64, D3D_INTERPOLATION_UNDEFINED,
                                                    (D3D_INTERPOLATION_MODE)0xFF };
static const HC_LINK_SEMANTIC HcSemTarget = { "SV_Target", D3D_NAME_TARGET, 0, 4, 0, FALSE, 0, 7, 0, 4, FALSE, FALSE, TRUE,
                                              D3D_REGISTER_COMPONENT_UNKNOWN, TRUE, 10, 0xFF, 2, 0xEC, D3D_INTERPOLATION_UNDEFINED,
                                              D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemDepth = { "SV_Depth", D3D_NAME_DEPTH, 0, 4, 0, FALSE, 0, 0, 0, 1, FALSE, TRUE, TRUE,
                                             D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 11, 0xFF, 0xC, 0xEC, D3D_INTERPOLATION_UNDEFINED,
                                             D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemDepthLess = { "SV_DepthLessEqual", D3D_NAME_DEPTH_LESS_EQUAL, 0, 5, 0, FALSE, 0, 0, 0, 1, FALSE, TRUE, TRUE,
                                                 D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 12, 0xFF, 0x27, 0xEC, D3D_INTERPOLATION_UNDEFINED,
                                                 D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemDepthGreater = { "SV_DepthGreaterEqual", D3D_NAME_DEPTH_GREATER_EQUAL, 0, 5, 0, FALSE, 0, 0, 0, 1, FALSE, TRUE,
                                                    TRUE, D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 13, 0xFF, 0x26, 0xEC,
                                                    D3D_INTERPOLATION_UNDEFINED, D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemVertexAny = { nullptr, D3D_NAME_UNDEFINED, 0, 4, 0, FALSE, 0, MAXUINT, 0, 4, TRUE, FALSE, TRUE,
                                                 D3D_REGISTER_COMPONENT_UNKNOWN, FALSE, 0, 1, 2, 0x5F, D3D_INTERPOLATION_UNDEFINED,
                                                 D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemPixelAny = { nullptr, D3D_NAME_UNDEFINED, 0, 4, 0, FALSE, 0, MAXUINT, 0, 4, TRUE, FALSE, TRUE,
                                                D3D_REGISTER_COMPONENT_UNKNOWN, FALSE, 0, 1, 0xFF, 0x62, D3D_INTERPOLATION_LINEAR,
                                                D3D_INTERPOLATION_CONSTANT };
static const HC_LINK_SEMANTIC HcSemLegacyPosition = { "SV_Position", D3D_NAME_POSITION, 1, 2, 0, FALSE, 0, 0, 4, 4, FALSE, FALSE, TRUE,
                                                      D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 3, 1, 2, 0x64, D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE,
                                                      D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_CENTROID };
static const HC_LINK_SEMANTIC HcSemLegacyTarget = { "SV_Target", D3D_NAME_TARGET, 0, 2, 0, FALSE, 0, 3, 4, 4, FALSE, FALSE, TRUE,
                                                    D3D_REGISTER_COMPONENT_FLOAT32, TRUE, 10, 0xFF, 2, 0xEC, D3D_INTERPOLATION_UNDEFINED,
                                                    D3D_INTERPOLATION_UNDEFINED };
static const HC_LINK_SEMANTIC HcSemLegacyDepth = { "SV_Depth", D3D_NAME_DEPTH, 0, 2, 0, FALSE, 0, 0, 1, 1, FALSE, TRUE, TRUE,
                                                   D3D_REGISTER_COMPONENT_FLOAT32, FALSE, 11, 0xFF, 0xC, 0xEC, D3D_INTERPOLATION_UNDEFINED,
                                                   D3D_INTERPOLATION_UNDEFINED };

static const HC_LINK_SEMANTIC* const HcVertexInputs[] = { &HcSemVertexId, &HcSemInstanceId, &HcSemVertexAny };
static const HC_LINK_SEMANTIC* const HcVertexOutputs[] = { &HcSemPosition, &HcSemClipDistance, &HcSemCullDistance, &HcSemVertexAny };
static const HC_LINK_SEMANTIC* const HcLegacyVertexInputs[] = { &HcSemVertexAny };
static const HC_LINK_SEMANTIC* const HcLegacyVertexOutputs[] = { &HcSemLegacyPosition, &HcSemVertexAny };
static const HC_LINK_SEMANTIC* const HcPixelInputs[] = { &HcSemPosition, &HcSemCoverageIn, &HcSemCoverageIn, &HcSemPrimitiveId,
                                                         &HcSemSampleIndex, &HcSemFrontFace, &HcSemArrayIndex, &HcSemClipDistance,
                                                         &HcSemCullDistance, &HcSemPixelAny };
static const HC_LINK_SEMANTIC* const HcPixelOutputs[] = { &HcSemCoverageOut, &HcSemTarget, &HcSemDepth, &HcSemDepthLess,
                                                          &HcSemDepthGreater, &HcSemPixelAny };
static const HC_LINK_SEMANTIC* const HcLegacyPixelInputs[] = { &HcSemLegacyPosition, &HcSemPixelAny };
static const HC_LINK_SEMANTIC* const HcLegacyPixelOutputs[] = { &HcSemLegacyTarget, &HcSemLegacyDepth, &HcSemPixelAny };

#define HC_NO_LIMIT MAXUINT

static const HC_LINK_PROFILE HcProfileVs40 = { 4, 0, D3D_FEATURE_LEVEL_10_0, D3D10_SB_VERTEX_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               16, 32, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0400, HcVertexInputs, HcVertexOutputs };
static const HC_LINK_PROFILE HcProfileVs41 = { 4, 1, D3D_FEATURE_LEVEL_10_1, D3D10_SB_VERTEX_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               32, 32, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0401, HcVertexInputs, HcVertexOutputs };
static const HC_LINK_PROFILE HcProfileVs50 = { 5, 0, D3D_FEATURE_LEVEL_11_0, D3D10_SB_VERTEX_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               32, 32, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0500, HcVertexInputs, HcVertexOutputs };
static const HC_LINK_PROFILE HcProfilePs40 = { 4, 0, D3D_FEATURE_LEVEL_10_0, D3D10_SB_PIXEL_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               32, 8, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0400, HcPixelInputs, HcPixelOutputs };
static const HC_LINK_PROFILE HcProfilePs41 = { 4, 1, D3D_FEATURE_LEVEL_10_1, D3D10_SB_PIXEL_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               32, 8, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0401, HcPixelInputs, HcPixelOutputs };
static const HC_LINK_PROFILE HcProfilePs50 = { 5, 0, D3D_FEATURE_LEVEL_11_0, D3D10_SB_PIXEL_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               32, 8, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE,
                                               0xFFFE0500, HcPixelInputs, HcPixelOutputs };
static const HC_LINK_PROFILE HcProfileCs50 = { 5, 0, D3D_FEATURE_LEVEL_11_0, D3D11_SB_COMPUTE_SHADER, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT,
                                               0, 0, 4096, 128, 16, 64, 15, 4096, HC_NO_LIMIT, HC_NO_LIMIT, HC_NO_LIMIT, TRUE, 0,
                                               nullptr, nullptr };
static const HC_LINK_PROFILE HcLegacyVs91 = { 2, 0, D3D_FEATURE_LEVEL_9_1, D3D10_SB_VERTEX_SHADER, 256, 256, 256, 16, 8, 12, 128, 16, 0, 0, 0,
                                              256, 16, 16, TRUE, 0xFFFE0400, HcLegacyVertexInputs, HcLegacyVertexOutputs };
static const HC_LINK_PROFILE HcLegacyVs93 = { 2, 1, D3D_FEATURE_LEVEL_9_3, D3D10_SB_VERTEX_SHADER, 256, 256, 256, 16, 8, 32, 128, 16, 0, 0, 0,
                                              256, 16, 16, TRUE, 0xFFFE0400, HcLegacyVertexInputs, HcLegacyVertexOutputs };
static const HC_LINK_PROFILE HcLegacyPs91 = { 2, 0, D3D_FEATURE_LEVEL_9_1, D3D10_SB_PIXEL_SHADER, 96, 64, 32, 8, 4, 12, 128, 16, 0, 0, 0,
                                              32, 0, 0, FALSE, 0xFFFF0400, HcLegacyPixelInputs, HcLegacyPixelOutputs };
static const HC_LINK_PROFILE HcLegacyPs93 = { 2, 1, D3D_FEATURE_LEVEL_9_3, D3D10_SB_PIXEL_SHADER, 512, 512, 512, 8, 4, 32, 128, 16, 0, 0, 0,
                                              32, 0, 0, TRUE, 0xFFFE0400, HcLegacyPixelInputs, HcLegacyPixelOutputs };

/* The targets Link accepts, matched by exact name */
static const HC_LINK_TARGET HcLinkTargets[] =
{
    { "vs_4_0", &HcProfileVs40, nullptr },
    { "vs_4_0_level_9_1", &HcProfileVs40, &HcLegacyVs91 },
    { "vs_4_0_level_9_3", &HcProfileVs40, &HcLegacyVs93 },
    { "vs_4_1", &HcProfileVs41, nullptr },
    { "vs_5_0", &HcProfileVs50, nullptr },
    { "ps_4_0", &HcProfilePs40, nullptr },
    { "ps_4_0_level_9_1", &HcProfilePs40, &HcLegacyPs91 },
    { "ps_4_0_level_9_3", &HcProfilePs40, &HcLegacyPs93 },
    { "ps_4_1", &HcProfilePs41, nullptr },
    { "ps_5_0", &HcProfilePs50, nullptr },
    { "cs_5_0", &HcProfileCs50, nullptr },
};

BOOL
HcLinkIsDeclaration(
    _In_ UINT Opcode)
{
    if (Opcode == D3D10_SB_OPCODE_CUSTOMDATA || Opcode == D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT)
        return TRUE;
    if (Opcode >= D3D10_SB_OPCODE_DCL_RESOURCE && Opcode <= D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS)
        return TRUE;
    if (Opcode >= D3D11_SB_OPCODE_HS_DECLS && Opcode <= D3D11_SB_OPCODE_HS_JOIN_PHASE)
        return TRUE;
    return Opcode >= D3D11_SB_OPCODE_DCL_STREAM && Opcode <= D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED;
}

/* Walks one operand and any relative operands nested in its indices; returns the dword count or 0 */
static UINT
HcLinkSkipOperand(
    _In_reads_(Available) const UINT* Tokens,
    _In_ UINT Available,
    _Out_opt_ HC_LINK_OPERAND* Operand)
{
    UINT Token;
    UINT Used = 1;
    UINT Type;
    UINT Dims;

    if (Available == 0)
        return 0;

    Token = Tokens[0];
    Type = (Token >> 12) & 0xFF;
    Dims = (Token >> 20) & 3;
    if (Operand != nullptr)
    {
        Operand->Type = Type;
        Operand->IndexCount = Dims;
    }

    /* Extended operand tokens chain through bit 31 */
    if (Token & 0x80000000)
    {
        do
        {
            if (Used >= Available)
                return 0;
            Token = Tokens[Used++];
        } while (Token & 0x80000000);
    }

    if (Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        UINT Count = (Tokens[0] & 3) == D3D10_SB_OPERAND_4_COMPONENT ? 4 : 1;

        if (Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
            Count *= 2;
        if (Used + Count > Available)
            return 0;
        return Used + Count;
    }

    for (UINT Dim = 0; Dim < Dims; Dim++)
    {
        UINT Representation = (Tokens[0] >> (22 + 3 * Dim)) & 7;
        UINT Immediate = 0;
        UINT Nested;

        if (Operand != nullptr)
        {
            Operand->Representation[Dim] = Representation;
            Operand->IndexPosition[Dim] = MAXUINT;
        }

        switch (Representation)
        {
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE:
                Immediate = 1;
                break;
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64_PLUS_RELATIVE:
                Immediate = 2;
                break;
            case D3D10_SB_OPERAND_INDEX_RELATIVE:
                break;
            default:
                return 0;
        }

        if (Used + Immediate > Available)
            return 0;
        if (Operand != nullptr && Immediate != 0)
            Operand->IndexPosition[Dim] = Used;
        Used += Immediate;

        if (Representation >= D3D10_SB_OPERAND_INDEX_RELATIVE)
        {
            Nested = HcLinkSkipOperand(Tokens + Used, Available - Used, nullptr);
            if (Nested == 0)
                return 0;
            Used += Nested;
        }
    }

    return Used;
}

BOOL
HcLinkParseInstruction(
    _In_reads_(Available) const UINT* Tokens,
    _In_ UINT Available,
    _Out_ HC_LINK_INSTRUCTION* Instruction)
{
    const HC_SM4_OPCODE_INFO* Info;
    UINT Position = 1;
    UINT Token;

    ZeroMemory(Instruction, sizeof(*Instruction));
    if (Available == 0)
        return FALSE;

    Token = Tokens[0];
    Instruction->Opcode = Token & 0x7FF;
    if (Instruction->Opcode == D3D10_SB_OPCODE_CUSTOMDATA)
    {
        if (Available < 2 || Tokens[1] < 2 || Tokens[1] > Available)
            return FALSE;
        Instruction->Length = Tokens[1];
        return TRUE;
    }

    Instruction->Length = (Token >> 24) & 0x7F;
    if (Instruction->Length == 0 || Instruction->Length > Available)
        return FALSE;
    if (HcLinkIsDeclaration(Instruction->Opcode))
        return TRUE;

    /* Extended opcode tokens chain through bit 31 */
    while (Token & 0x80000000)
    {
        if (Position >= Instruction->Length)
            return FALSE;
        Token = Tokens[Position++];
        Instruction->ExtendedCount++;
    }

    /* An interface call names its function table before the interface operand */
    if (Instruction->Opcode == D3D11_SB_OPCODE_INTERFACE_CALL)
        Position++;

    Info = HcSm4GetOpcodeInfo(Instruction->Opcode);
    if (Info == nullptr)
        return FALSE;

    for (UINT Index = 0; Index < Info->OperandCount && Index < HC_SM4_MAX_OPERANDS; Index++)
    {
        HC_LINK_OPERAND* Operand = &Instruction->Operand[Index];
        UINT Used;

        if (Position >= Instruction->Length)
            return FALSE;

        Used = HcLinkSkipOperand(Tokens + Position, Instruction->Length - Position, Operand);
        if (Used == 0)
            return FALSE;

        Operand->Position = Position;
        for (UINT Dim = 0; Dim < Operand->IndexCount; Dim++)
        {
            if (Operand->IndexPosition[Dim] != MAXUINT)
                Operand->IndexPosition[Dim] += Position;
        }

        Position += Used;
        Instruction->OperandCount++;
    }

    return TRUE;
}

HcFunctionLinker::HcFunctionLinker(VOID)
{
    InitializeCriticalSection(&Lock);
}

HcFunctionLinker::~HcFunctionLinker(VOID)
{
    if (Entry != nullptr)
        Entry->Release();
    for (HcBoundModule* Library : Libraries)
        Library->Release();
    DeleteCriticalSection(&Lock);
}

HRESULT
HcFunctionLinker::Error(
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    Messages += HcFormat("error X%u: ", Number) + HcFormatV(Format, Arguments) + "\n";
    va_end(Arguments);
    return E_FAIL;
}

STDMETHODIMP
HcFunctionLinker::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D11Linker))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D11Linker*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcFunctionLinker::AddRef(VOID)
{
    HcLinkerLock Guard(&Lock);

    return ++RefCount;
}

STDMETHODIMP_(ULONG)
HcFunctionLinker::Release(VOID)
{
    ULONG Remaining;

    EnterCriticalSection(&Lock);
    Remaining = --RefCount;
    LeaveCriticalSection(&Lock);

    if (Remaining == 0)
        delete this;
    return Remaining;
}

STDMETHODIMP
HcFunctionLinker::UseLibrary(
    _In_ ID3D11ModuleInstance* Library)
{
    HcLinkerLock Guard(&Lock);
    void* Found = nullptr;
    HRESULT hr;

    if (Library == nullptr)
    {
        Error(HC_LINK_E_ARGUMENT, HC_LINKER "UseLibraryWithNamespace: NULL parameter");
        return E_INVALIDARG;
    }

    hr = Library->QueryInterface(HC_IID_BOUND_MODULE, &Found);
    if (FAILED(hr))
        return hr;

    Libraries.push_back(static_cast<HcBoundModule*>(Found));
    return S_OK;
}

STDMETHODIMP
HcFunctionLinker::AddClipPlaneFromCBuffer(
    _In_ UINT BufferSlot,
    _In_ UINT BufferEntry)
{
    HcLinkerLock Guard(&Lock);
    HC_CLIP_PLANE Plane;

    if (BufferSlot > HC_LINK_MAX_CLIP_BUFFER)
    {
        Error(HC_LINK_E_CLIP_ARGUMENT, HC_LINKER "AddClipPlaneFromCBuffer: cbuffer slot index is too large (max=%u)",
              HC_LINK_MAX_CLIP_BUFFER);
        return E_INVALIDARG;
    }
    if (BufferEntry > HC_LINK_MAX_CLIP_ENTRY)
    {
        Error(HC_LINK_E_CLIP_ARGUMENT, HC_LINKER "AddClipPlaneFromCBuffer: cbuffer entry index is too large (max=%u)",
              HC_LINK_MAX_CLIP_ENTRY);
        return E_INVALIDARG;
    }

    for (const HC_CLIP_PLANE& Existing : ClipPlanes)
    {
        if (Existing.Slot == BufferSlot && Existing.Entry == BufferEntry)
        {
            Error(HC_LINK_E_CLIP_ARGUMENT,
                  HC_LINKER "AddClipPlaneFromCBuffer: clipplane for cbuffer %u entry %u has already been specified",
                  BufferSlot, BufferEntry);
            return E_INVALIDARG;
        }
    }

    if (ClipPlanes.size() >= HC_LINK_MAX_CLIP_PLANES)
    {
        return Error(HC_LINK_E_CLIP_COUNT,
                     HC_LINKER "AddClipPlaneFromCBuffer: the maximum allowed number of clipplane fron a cbuffer is %u",
                     HC_LINK_MAX_CLIP_PLANES);
    }

    Plane.Slot = BufferSlot;
    Plane.Entry = BufferEntry;
    Plane.Register = MAXUINT;
    Plane.Component = MAXUINT;
    ClipPlanes.push_back(Plane);
    return S_OK;
}

/* Slot a binding table maps Source to, or HC_BIND_UNUSED when Source is out of the table */
static const HC_VIEW_BINDING*
HcLinkFindView(
    _In_ const std::vector<HC_VIEW_BINDING>& Table,
    _In_ UINT Source)
{
    if (Source >= Table.size())
        return nullptr;
    return &Table[Source];
}

static BOOL
HcLinkIsBound(
    _In_ UINT Slot)
{
    return Slot != HC_BIND_UNUSED && Slot != HC_BIND_PENDING;
}

/* Merges the properties a declaration gives a real slot; FALSE when they clash with an earlier one */
static BOOL
HcLinkMergeView(
    _Inout_ std::vector<HC_LINK_VIEW>* Table,
    _In_ UINT Slot,
    _In_ const HC_LINK_VIEW& View,
    _In_ BOOL MergeFlags)
{
    HC_LINK_VIEW Merged = View;
    HC_LINK_VIEW& Existing = (*Table)[Slot];

    if (!Existing.Used)
    {
        Existing = View;
        return TRUE;
    }

    if (MergeFlags)
        Merged.Flags |= Existing.Flags;

    if (Merged.Opcode != Existing.Opcode || Merged.Dimension != Existing.Dimension || Merged.Stride != Existing.Stride ||
        Merged.Flags != Existing.Flags || memcmp(Merged.ReturnType, Existing.ReturnType, sizeof(Merged.ReturnType)) != 0)
    {
        Existing = Merged;
        return FALSE;
    }

    return TRUE;
}

HRESULT
HcFunctionLinker::RecordComputeView(
    _In_ const UINT* Tokens,
    _In_ UINT Length)
{
    UINT Opcode = Tokens[0] & 0x7FF;
    const HC_VIEW_BINDING* Binding;
    HC_LINK_VIEW View = {};
    UINT Source;
    UINT Slot;

    if (Length < 3)
        return E_FAIL;

    Source = Tokens[2];
    View.Used = TRUE;

    if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED ||
        Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW ||
        Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED)
    {
        if (Source >= HC_LINK_SHADER_UAVS)
            return E_FAIL;

        Binding = HcLinkFindView(Entry->Uavs, Source);
        if (Binding == nullptr)
            return E_FAIL;
        Slot = Binding->Slot;
        if (!HcLinkIsBound(Slot))
            return Error(HC_LINK_E_UAV, HC_LINKER "Link: remapping has not been specified for UAV slot %u", Source);
        if (Slot >= Profile->UavSlots)
        {
            return Error(HC_LINK_E_UAV, HC_LINKER "Link: UAV slot %u maps to real slot %u that is too big (max=%u)",
                         Source, Slot, Profile->UavSlots);
        }

        View.Opcode = Opcode;
        View.Flags = Tokens[0] & (D3D11_SB_GLOBALLY_COHERENT_ACCESS | HC_LINK_ORDERED_ACCESS | D3D11_SB_UAV_HAS_ORDER_PRESERVING_COUNTER);
        if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED)
        {
            if (Length < 4)
                return E_FAIL;
            View.Dimension = DECODE_D3D10_SB_RESOURCE_DIMENSION(Tokens[0]);
            for (UINT Lane = 0; Lane < 4; Lane++)
                View.ReturnType[Lane] = (Tokens[3] >> (4 * Lane)) & 0xF;
        }
        else if (Opcode == D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED)
        {
            if (Length < 4)
                return E_FAIL;
            View.Stride = Tokens[3];
        }

        if (Slot >= UavViews.size())
            UavViews.resize(Slot + 1);
        if (!HcLinkMergeView(&UavViews, Slot, View, TRUE))
            return Error(HC_LINK_E_UAV, HC_LINKER "Link: several UAVs/SRVs with incompatible properties map to slot %u", Slot);
        return S_OK;
    }

    if (Source >= HC_LINK_SHADER_RESOURCES)
        return E_FAIL;

    Binding = HcLinkFindView(Entry->Resources, Source);
    if (Binding == nullptr)
        return E_FAIL;
    Slot = Binding->Slot;
    if (!HcLinkIsBound(Slot))
        return Error(HC_LINK_E_RESOURCE, HC_LINKER "Link: remapping has not been specified for resource slot %u", Source);

    View.Dimension = Opcode == D3D10_SB_OPCODE_DCL_RESOURCE ? DECODE_D3D10_SB_RESOURCE_DIMENSION(Tokens[0]) : 0;
    if (Binding->AsUav)
    {
        if (Opcode == D3D10_SB_OPCODE_DCL_RESOURCE && View.Dimension != D3D10_SB_RESOURCE_DIMENSION_BUFFER &&
            View.Dimension != D3D11_SB_RESOURCE_DIMENSION_RAW_BUFFER &&
            View.Dimension != D3D11_SB_RESOURCE_DIMENSION_STRUCTURED_BUFFER)
        {
            return Error(HC_LINK_E_RESOURCE,
                         HC_LINKER "Link: remapping of resource (slot %u) to UAV (slot %u) is allowed only for buffers", Source,
                         Slot);
        }
        if (Slot >= Profile->UavSlots)
        {
            return Error(HC_LINK_E_RESOURCE,
                         HC_LINKER "Link: resource slot %u maps to real UAV slot %u that is too big (max=%u)", Source, Slot,
                         Profile->UavSlots);
        }
    }
    else if (Slot >= Profile->ResourceSlots)
    {
        return Error(HC_LINK_E_RESOURCE,
                     HC_LINKER "Link: resource slot %u maps to real resource slot %u that is too big (max=%u)", Source, Slot,
                     Profile->ResourceSlots);
    }

    switch (Opcode)
    {
        case D3D10_SB_OPCODE_DCL_RESOURCE:
            if (Length < 4)
                return E_FAIL;
            View.Opcode = Binding->AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED : D3D10_SB_OPCODE_DCL_RESOURCE;
            for (UINT Lane = 0; Lane < 4; Lane++)
                View.ReturnType[Lane] = (Tokens[3] >> (4 * Lane)) & 0xF;
            if (!Binding->AsUav)
                View.Flags = DECODE_D3D10_SB_RESOURCE_SAMPLE_COUNT(Tokens[0]);
            break;
        case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
            View.Opcode = Binding->AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW : D3D11_SB_OPCODE_DCL_RESOURCE_RAW;
            break;
        default:
            if (Length < 4)
                return E_FAIL;
            View.Opcode = Binding->AsUav ? D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED : D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED;
            View.Stride = Tokens[3];
            break;
    }

    std::vector<HC_LINK_VIEW>* Table = Binding->AsUav ? &UavViews : &ResourceViews;

    if (Slot >= Table->size())
        Table->resize(Slot + 1);
    if (!HcLinkMergeView(Table, Slot, View, FALSE))
    {
        return Error(HC_LINK_E_RESOURCE, HC_LINKER "Link: several virtual resources with incompatible properties map to real %s slot %u",
                     Binding->AsUav ? "UAV" : "resource", Slot);
    }

    return S_OK;
}

static UINT
HcLinkPackReturnTypes(
    _In_reads_(4) const UINT* ReturnType)
{
    return ReturnType[0] | (ReturnType[1] << 4) | (ReturnType[2] << 8) | (ReturnType[3] << 12);
}

VOID
HcFunctionLinker::EmitComputeViews(
    _Inout_ std::vector<UINT>* Code)
{
    for (UINT Slot = 0; Slot < ResourceViews.size(); Slot++)
    {
        const HC_LINK_VIEW& View = ResourceViews[Slot];

        if (!View.Used)
            continue;

        switch (View.Opcode)
        {
            case D3D10_SB_OPCODE_DCL_RESOURCE:
                Code->push_back(D3D10_SB_OPCODE_DCL_RESOURCE | ENCODE_D3D10_SB_RESOURCE_DIMENSION(View.Dimension) |
                                ENCODE_D3D10_SB_RESOURCE_SAMPLE_COUNT(View.Flags) | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
                Code->push_back(0x00107000);
                Code->push_back(Slot);
                Code->push_back(HcLinkPackReturnTypes(View.ReturnType));
                break;
            case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
                Code->push_back(D3D11_SB_OPCODE_DCL_RESOURCE_RAW | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(3));
                Code->push_back(0x00107000);
                Code->push_back(Slot);
                break;
            case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
                Code->push_back(D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
                Code->push_back(0x00107000);
                Code->push_back(Slot);
                Code->push_back(View.Stride);
                break;
        }
    }

    for (UINT Slot = 0; Slot < UavViews.size(); Slot++)
    {
        const HC_LINK_VIEW& View = UavViews[Slot];

        if (!View.Used)
            continue;

        switch (View.Opcode)
        {
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
                Code->push_back(D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED | ENCODE_D3D10_SB_RESOURCE_DIMENSION(View.Dimension) |
                                View.Flags | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
                Code->push_back(0x0011E000);
                Code->push_back(Slot);
                Code->push_back(HcLinkPackReturnTypes(View.ReturnType));
                break;
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
                Code->push_back(D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW | View.Flags | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(3));
                Code->push_back(0x0011E000);
                Code->push_back(Slot);
                break;
            case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
                Code->push_back(D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED | View.Flags |
                                ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(4));
                Code->push_back(0x0011E000);
                Code->push_back(Slot);
                Code->push_back(View.Stride);
                break;
        }

        if (Slot >= HC_LINK_BASIC_UAVS)
            FeatureFlags |= D3D_SHADER_REQUIRES_64_UAVS;
    }
}

static BOOL
HcLinkIsViewDeclaration(
    _In_ UINT Opcode)
{
    switch (Opcode)
    {
        case D3D10_SB_OPCODE_DCL_RESOURCE:
        case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
        case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
            return TRUE;
    }

    return FALSE;
}

/* Rewrites a buffer load from a resource rebound as a UAV into a typed UAV load */
static HRESULT
HcLinkRewriteLoad(
    _Inout_ HcFunctionLinker* Linker,
    _In_ const std::vector<UINT>& Instruction,
    _In_ const HC_LINK_INSTRUCTION& Parsed,
    _Inout_ std::vector<UINT>* Code)
{
    UINT Opcode = Parsed.Opcode == D3D10_SB_OPCODE_LD ? D3D11_SB_OPCODE_LD_UAV_TYPED : D3DWDDM1_3_SB_OPCODE_LD_UAV_TYPED_FEEDBACK;
    UINT ResourceOperand = Parsed.Opcode == D3D10_SB_OPCODE_LD ? 2 : 3;
    UINT Body = 1 + Parsed.ExtendedCount;
    UINT NewExtended = 0;
    UINT Start = (UINT)Code->size();

    if (Parsed.ExtendedCount != 0)
    {
        const UINT* Extended = &Instruction[1];

        /* Only the second extended token is checked for texel offsets */
        if (Parsed.ExtendedCount > 1 && (Extended[1] & 0x3F) == D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS &&
            (Extended[1] & 0x001FFE00) != 0)
        {
            return Linker->Error(HC_LINK_E_RESOURCE, HC_LINKER "Link: failed to remap SRV to UAV (slot=%u)",
                                 Instruction[Parsed.Operand[ResourceOperand].IndexPosition[0]]);
        }
        NewExtended = 2;
    }

    Code->push_back((Instruction[0] & 0x00FFF800) | Opcode | (NewExtended ? 0x80000000 : 0));
    if (NewExtended != 0)
    {
        const HC_LINK_VIEW& View = Linker->UavViews[Instruction[Parsed.Operand[ResourceOperand].IndexPosition[0]]];

        Code->push_back(0x80000000 | D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM | (View.Dimension << 6));
        Code->push_back(D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE | (HcLinkPackReturnTypes(View.ReturnType) << 6));
    }

    Code->insert(Code->end(), Instruction.begin() + Body, Instruction.end());
    (*Code)[Start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH((UINT)Code->size() - Start);

    for (UINT Index = NewExtended; Index < Parsed.ExtendedCount; Index++)
        Code->push_back(D3D10_SB_OPCODE_NOP | ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH(1));

    return S_OK;
}

HRESULT
HcFunctionLinker::RemapComputeCode(
    _Inout_ HcContainerWriter* Writer,
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size)
{
    std::vector<UINT> Tokens(Size / 4);
    std::vector<UINT> Code;
    HC_LINK_INSTRUCTION Parsed;
    BOOL ViewsEmitted = FALSE;
    UINT Position;
    UINT End;
    HRESULT hr;

    if (Size < 8)
        return E_FAIL;
    memcpy(Tokens.data(), Chunk, Tokens.size() * 4);
    End = std::min(Tokens[1], (UINT)Tokens.size());

    /* The declarations decide which real slots get declared and how */
    for (Position = 2; Position < End; Position += Parsed.Length)
    {
        if (!HcLinkParseInstruction(&Tokens[Position], End - Position, &Parsed))
            return E_FAIL;
        if (!HcLinkIsDeclaration(Parsed.Opcode))
            break;
        if (HcLinkIsViewDeclaration(Parsed.Opcode))
        {
            hr = RecordComputeView(&Tokens[Position], Parsed.Length);
            if (FAILED(hr))
                return hr;
        }
    }

    Code.push_back(ENCODE_D3D10_SB_TOKENIZED_PROGRAM_VERSION_TOKEN(Profile->ProgramType, Profile->Major, Profile->Minor));
    Code.push_back(0);

    for (Position = 2; Position < End; Position += Parsed.Length)
    {
        std::vector<UINT> Instruction;
        BOOL Rebound = FALSE;

        if (!HcLinkParseInstruction(&Tokens[Position], End - Position, &Parsed))
            return E_FAIL;

        if (Parsed.Opcode == D3D10_SB_OPCODE_CUSTOMDATA)
        {
            /* Only the immediate constant buffer survives; comments and debug data are dropped */
            if (DECODE_D3D10_SB_CUSTOMDATA_CLASS(Tokens[Position]) == D3D10_SB_CUSTOMDATA_DCL_IMMEDIATE_CONSTANT_BUFFER)
                Code.insert(Code.end(), Tokens.begin() + Position, Tokens.begin() + Position + Parsed.Length);
            continue;
        }

        if (HcLinkIsViewDeclaration(Parsed.Opcode))
        {
            if (!ViewsEmitted)
                EmitComputeViews(&Code);
            ViewsEmitted = TRUE;
            continue;
        }

        if (HcLinkIsDeclaration(Parsed.Opcode))
        {
            Code.insert(Code.end(), Tokens.begin() + Position, Tokens.begin() + Position + Parsed.Length);
            continue;
        }

        Instruction.assign(Tokens.begin() + Position, Tokens.begin() + Position + Parsed.Length);
        for (UINT Index = 0; Index < Parsed.OperandCount; Index++)
        {
            const HC_LINK_OPERAND& Operand = Parsed.Operand[Index];
            const HC_VIEW_BINDING* Binding;
            UINT* Register;

            if (Operand.IndexCount == 0 || Operand.IndexPosition[0] == MAXUINT)
                continue;
            Register = &Instruction[Operand.IndexPosition[0]];

            if (Operand.Type == D3D10_SB_OPERAND_TYPE_RESOURCE)
            {
                Binding = HcLinkFindView(Entry->Resources, *Register);
                if (Binding == nullptr)
                    return E_FAIL;
                *Register = Binding->Slot;
                if (Binding->AsUav)
                {
                    Instruction[Operand.Position] = (Instruction[Operand.Position] & ~0x000FF000u) |
                                                    (D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW << 12);
                    Rebound = TRUE;
                }
            }
            else if (Operand.Type == D3D11_SB_OPERAND_TYPE_UNORDERED_ACCESS_VIEW)
            {
                Binding = HcLinkFindView(Entry->Uavs, *Register);
                if (Binding == nullptr)
                    return E_FAIL;
                *Register = Binding->Slot;
            }
        }

        if (Rebound && (Parsed.Opcode == D3D10_SB_OPCODE_LD || Parsed.Opcode == D3DWDDM1_3_SB_OPCODE_LD_FEEDBACK))
        {
            hr = HcLinkRewriteLoad(this, Instruction, Parsed, &Code);
            if (FAILED(hr))
                return hr;
            continue;
        }

        Code.insert(Code.end(), Instruction.begin(), Instruction.end());
    }

    Code[1] = (UINT)Code.size();
    return Writer->Add(HC_TAG_SHEX, Code.data(), (UINT)(Code.size() * 4));
}

HRESULT
HcFunctionLinker::RemapComputeShader(
    _Inout_ HcContainerWriter* Writer)
{
    const HcContainer& Source = Entry->Module->Container;
    HRESULT hr;

    FeatureFlags = 0;
    for (UINT Index = 0; Index < Source.GetChunkCount(); Index++)
    {
        UINT Tag = Source.GetTag(Index);
        UINT Size = Source.GetSize(Index);
        const BYTE* Data = Source.GetData(Index);

        if (Size == 0)
            continue;

        if (Tag == HC_TAG_SFI0)
        {
            UINT64 Flags = 0;

            memcpy(&Flags, Data, std::min(Size, (UINT)sizeof(Flags)));
            FeatureFlags |= Flags;
            continue;
        }

        /* Reflection and statistics describe the original bindings, so they are left out */
        if (Tag == HC_TAG_RDEF || Tag == HC_TAG_STAT || Tag == HC_TAG_CRPT)
            continue;

        if (Tag == HC_TAG_SHEX)
            hr = RemapComputeCode(Writer, Data, Size);
        else
            hr = Writer->Add(Tag, Data, Size);
        if (FAILED(hr))
            return hr;
    }

    if (FeatureFlags != 0)
        return Writer->Add(HC_TAG_SFI0, &FeatureFlags, sizeof(FeatureFlags));
    return S_OK;
}

STDMETHODIMP
HcFunctionLinker::Link(
    _In_ ID3D11ModuleInstance* EntryInstance,
    _In_ LPCSTR EntryName,
    _In_ LPCSTR Name,
    _In_ UINT Flags,
    _Out_ ID3DBlob** Code,
    _Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors)
{
    HcLinkerLock Guard(&Lock);
    HcContainerWriter Writer;
    void* Found = nullptr;
    HcBoundModule* Instance;
    HRESULT hr = S_OK;

    UNREFERENCED_PARAMETER(EntryName);
    UNREFERENCED_PARAMETER(Flags);

    if (EntryInstance == nullptr)
    {
        Error(HC_LINK_E_ARGUMENT, HC_LINKER "SetEntry: entry cannot be NULL");
        hr = E_INVALIDARG;
    }
    else if (Name == nullptr)
    {
        Error(HC_LINK_E_ARGUMENT, HC_LINKER "SetEntry: shader target name cannot be NULL");
        hr = E_INVALIDARG;
    }
    else if (Code == nullptr)
    {
        Error(HC_LINK_E_ARGUMENT, HC_LINKER "Link: NULL parameter");
        hr = E_INVALIDARG;
    }

    if (SUCCEEDED(hr))
    {
        *Code = nullptr;
        if (Errors != nullptr)
            *Errors = nullptr;

        if (Entry != nullptr)
        {
            hr = Error(HC_LINK_E_ENTRY_SET, HC_LINKER "SetEntry: entry has already been set");
            goto Done;
        }

        Target = nullptr;
        for (const HC_LINK_TARGET& Candidate : HcLinkTargets)
        {
            if (strcmp(Candidate.Name, Name) == 0)
            {
                Target = &Candidate;
                break;
            }
        }
        if (Target == nullptr)
        {
            Error(HC_LINK_E_ARGUMENT, HC_LINKER "SetEntry: unsupported shader target '%s'", Name);
            hr = E_INVALIDARG;
            goto Done;
        }
        TargetName = Name;

        hr = EntryInstance->QueryInterface(HC_IID_BOUND_MODULE, &Found);
        if (FAILED(hr))
            goto Done;
        Instance = static_cast<HcBoundModule*>(Found);

        if (Instance->Kind != HcInstanceGraph && (Instance->Module == nullptr || !Instance->Module->IsShader))
        {
            Instance->Release();
            Error(HC_LINK_E_ARGUMENT, HC_LINKER "SetEntry: only FLG and cs_5_0 entries are supported currently");
            hr = E_INVALIDARG;
            goto Done;
        }

        Entry = Instance;
        Profile = Target->Profile;
        ResourceViews.assign(Profile->ResourceSlots, HC_LINK_VIEW());
        UavViews.assign(Profile->UavSlots, HC_LINK_VIEW());

        if (Entry->Kind == HcInstanceGraph)
            hr = E_NOTIMPL;
        else
            hr = RemapComputeShader(&Writer);

        if (SUCCEEDED(hr))
            hr = Writer.ToBlob(HcHashRetailData, Code);
    }

Done:
    if (Errors != nullptr)
    {
        if (FAILED(hr) && Messages.empty())
            Error(HC_LINK_E_GENERATE, HC_LINKER "Link: failed to generate byte code");
        if (!Messages.empty())
            HcCreateBlobFrom(Messages.c_str(), Messages.size() + 1, Errors);
    }

    return hr;
}

extern "C"
HRESULT
WINAPI
D3DCreateLinker(
    _Out_ ID3D11Linker** ppLinker)
{
    HcFunctionLinker* Linker;

    if (ppLinker == nullptr)
        return E_INVALIDARG;

    *ppLinker = nullptr;
    Linker = new (std::nothrow) HcFunctionLinker();
    if (Linker == nullptr)
        return E_OUTOFMEMORY;

    *ppLinker = Linker;
    return S_OK;
}
