/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shader model 4 and 5 token stream decoder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "sm4code.hpp"

/* Indexed by D3D10_SB_OPCODE_TYPE; unnamed rows are reserved opcodes */
static const HC_SM4_OPCODE_INFO HcSm4Opcodes[HC_SM4_OPCODE_COUNT] =
{
    { "add", 3, 0x06, HcSm4ClassFloat },
    { "and", 3, 0x06, HcSm4ClassBit },
    { "break", 0, 0x00, HcSm4ClassFlow },
    { "breakc", 1, 0x00, HcSm4ClassFlow },
    { "call", 1, 0x00, HcSm4ClassFlow },
    { "callc", 2, 0x00, HcSm4ClassFlow },
    { "case", 1, 0x00, HcSm4ClassFlow },
    { "continue", 0, 0x00, HcSm4ClassFlow },
    { "continuec", 1, 0x00, HcSm4ClassFlow },
    { "cut", 0, 0x00, HcSm4ClassFlow },
    { "default", 0, 0x00, HcSm4ClassFlow },
    { "deriv_rtx", 2, 0x02, HcSm4ClassFloat },
    { "deriv_rty", 2, 0x02, HcSm4ClassFloat },
    { "discard", 1, 0x00, HcSm4ClassFlow },
    { "div", 3, 0x06, HcSm4ClassFloat },
    { "dp2", 3, 0x06, HcSm4ClassFloat },
    { "dp3", 3, 0x06, HcSm4ClassFloat },
    { "dp4", 3, 0x06, HcSm4ClassFloat },
    { "else", 0, 0x00, HcSm4ClassFlow },
    { "emit", 0, 0x00, HcSm4ClassFlow },
    { "emit_then_cut", 0, 0x00, HcSm4ClassFlow },
    { "endif", 0, 0x00, HcSm4ClassFlow },
    { "endloop", 0, 0x00, HcSm4ClassFlow },
    { "endswitch", 0, 0x00, HcSm4ClassFlow },
    { "eq", 3, 0x00, HcSm4ClassFloat },
    { "exp", 2, 0x02, HcSm4ClassFloat },
    { "frc", 2, 0x02, HcSm4ClassFloat },
    { "ftoi", 2, 0x00, HcSm4ClassFloat },
    { "ftou", 2, 0x00, HcSm4ClassFloat },
    { "ge", 3, 0x00, HcSm4ClassFloat },
    { "iadd", 3, 0x06, HcSm4ClassInt },
    { "if", 1, 0x00, HcSm4ClassFlow },
    { "ieq", 3, 0x00, HcSm4ClassInt },
    { "ige", 3, 0x00, HcSm4ClassInt },
    { "ilt", 3, 0x00, HcSm4ClassInt },
    { "imad", 4, 0x0E, HcSm4ClassInt },
    { "imax", 3, 0x06, HcSm4ClassInt },
    { "imin", 3, 0x06, HcSm4ClassInt },
    { "imul", 4, 0x0C, HcSm4ClassInt },
    { "ine", 3, 0x00, HcSm4ClassInt },
    { "ineg", 2, 0x02, HcSm4ClassInt },
    { "ishl", 3, 0x02, HcSm4ClassInt },
    { "ishr", 3, 0x02, HcSm4ClassInt },
    { "itof", 2, 0x00, HcSm4ClassInt },
    { "label", 1, 0x00, HcSm4ClassFlow },
    { "ld", 3, 0x00, HcSm4ClassTexture },
    { "ldms", 4, 0x00, HcSm4ClassTexture },
    { "log", 2, 0x02, HcSm4ClassFloat },
    { "loop", 0, 0x00, HcSm4ClassFlow },
    { "lt", 3, 0x00, HcSm4ClassFloat },
    { "mad", 4, 0x0E, HcSm4ClassFloat },
    { "min", 3, 0x06, HcSm4ClassFloat },
    { "max", 3, 0x06, HcSm4ClassFloat },
    { "", 0, 0x00, HcSm4ClassFloat },
    { "mov", 2, 0x02, HcSm4ClassFloat },
    { "movc", 4, 0x0C, HcSm4ClassFloat },
    { "mul", 3, 0x06, HcSm4ClassFloat },
    { "ne", 3, 0x00, HcSm4ClassFloat },
    { "nop", 0, 0x00, HcSm4ClassFlow },
    { "not", 2, 0x02, HcSm4ClassBit },
    { "or", 3, 0x06, HcSm4ClassBit },
    { "resinfo", 3, 0x00, HcSm4ClassTexture },
    { "ret", 0, 0x00, HcSm4ClassFlow },
    { "retc", 1, 0x00, HcSm4ClassFlow },
    { "round_ne", 2, 0x02, HcSm4ClassFloat },
    { "round_ni", 2, 0x02, HcSm4ClassFloat },
    { "round_pi", 2, 0x02, HcSm4ClassFloat },
    { "round_z", 2, 0x02, HcSm4ClassFloat },
    { "rsq", 2, 0x02, HcSm4ClassFloat },
    { "sample", 4, 0x00, HcSm4ClassTexture },
    { "sample_c", 5, 0x00, HcSm4ClassTexture },
    { "sample_c_lz", 5, 0x00, HcSm4ClassTexture },
    { "sample_l", 5, 0x00, HcSm4ClassTexture },
    { "sample_d", 6, 0x00, HcSm4ClassTexture },
    { "sample_b", 5, 0x00, HcSm4ClassTexture },
    { "sqrt", 2, 0x02, HcSm4ClassFloat },
    { "switch", 1, 0x00, HcSm4ClassFlow },
    { "sincos", 3, 0x04, HcSm4ClassFloat },
    { "udiv", 4, 0x0C, HcSm4ClassUint },
    { "ult", 3, 0x00, HcSm4ClassUint },
    { "uge", 3, 0x00, HcSm4ClassUint },
    { "umul", 4, 0x0C, HcSm4ClassUint },
    { "umad", 4, 0x0E, HcSm4ClassUint },
    { "umax", 3, 0x06, HcSm4ClassUint },
    { "umin", 3, 0x06, HcSm4ClassUint },
    { "ushr", 3, 0x02, HcSm4ClassUint },
    { "utof", 2, 0x00, HcSm4ClassUint },
    { "xor", 3, 0x06, HcSm4ClassBit },
    { "dcl_resource", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_constantbuffer", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_sampler", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_indexrange", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_outputtopology", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_inputprimitive", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_maxout", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_input", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_sgv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_siv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_ps", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_ps_sgv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_ps_siv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_output", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_output_sgv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_output_siv", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_temps", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_indexableTemp", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_globalFlags", 0, 0x00, HcSm4ClassDeclaration },
    { "jmp", 0, 0x00, HcSm4ClassFlow },
    { "lod", 4, 0x00, HcSm4ClassTexture },
    { "gather4", 4, 0x00, HcSm4ClassTexture },
    { "samplepos", 3, 0x00, HcSm4ClassTexture },
    { "sampleinfo", 2, 0x00, HcSm4ClassTexture },
    { "", 0, 0x00, HcSm4ClassFloat },
    { "hs_decls", 0, 0x00, HcSm4ClassDeclaration },
    { "hs_control_point_phase", 0, 0x00, HcSm4ClassDeclaration },
    { "hs_fork_phase", 0, 0x00, HcSm4ClassDeclaration },
    { "hs_join_phase", 0, 0x00, HcSm4ClassDeclaration },
    { "emit_stream", 1, 0x00, HcSm4ClassFlow },
    { "cut_stream", 1, 0x00, HcSm4ClassFlow },
    { "emit_then_cut_stream", 1, 0x00, HcSm4ClassFlow },
    { "fcall", 1, 0x00, HcSm4ClassFlow },
    { "bufinfo", 2, 0x00, HcSm4ClassTexture },
    { "deriv_rtx_coarse", 2, 0x02, HcSm4ClassFloat },
    { "deriv_rtx_fine", 2, 0x02, HcSm4ClassFloat },
    { "deriv_rty_coarse", 2, 0x02, HcSm4ClassFloat },
    { "deriv_rty_fine", 2, 0x02, HcSm4ClassFloat },
    { "gather4_c", 5, 0x00, HcSm4ClassTexture },
    { "gather4_po", 5, 0x00, HcSm4ClassTexture },
    { "gather4_po_c", 6, 0x00, HcSm4ClassTexture },
    { "rcp", 2, 0x02, HcSm4ClassFloat },
    { "f32tof16", 2, 0x00, HcSm4ClassFloat },
    { "f16tof32", 2, 0x00, HcSm4ClassFloat },
    { "uaddc", 4, 0x0C, HcSm4ClassUint },
    { "usubb", 4, 0x0C, HcSm4ClassUint },
    { "countbits", 2, 0x02, HcSm4ClassBit },
    { "firstbit_hi", 2, 0x02, HcSm4ClassBit },
    { "firstbit_lo", 2, 0x02, HcSm4ClassBit },
    { "firstbit_shi", 2, 0x02, HcSm4ClassBit },
    { "ubfe", 4, 0x02, HcSm4ClassBit },
    { "ibfe", 4, 0x02, HcSm4ClassBit },
    { "bfi", 5, 0x02, HcSm4ClassBit },
    { "bfrev", 2, 0x02, HcSm4ClassBit },
    { "swapc", 5, 0x02, HcSm4ClassFloat },
    { "dcl_stream", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_function_body", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_function_table", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_interface", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_input_control_point_count", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_output_control_point_count", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_tessellator_domain", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_tessellator_partitioning", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_tessellator_output_primitive", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_hs_max_tessfactor", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_hs_fork_phase_instance_count", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_hs_join_phase_instance_count", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_thread_group", 0, 0x00, HcSm4ClassDeclaration },
    { "dcl_uav_typed", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_uav_raw", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_uav_structured", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_tgsm_raw", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_tgsm_structured", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_resource_raw", 1, 0x00, HcSm4ClassDeclaration },
    { "dcl_resource_structured", 1, 0x00, HcSm4ClassDeclaration },
    { "ld_uav_typed", 3, 0x00, HcSm4ClassMemory },
    { "store_uav_typed", 3, 0x00, HcSm4ClassMemory },
    { "ld_raw", 3, 0x00, HcSm4ClassMemory },
    { "store_raw", 3, 0x00, HcSm4ClassMemory },
    { "ld_structured", 4, 0x00, HcSm4ClassMemory },
    { "store_structured", 4, 0x00, HcSm4ClassMemory },
    { "atomic_and", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_or", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_xor", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_cmp_store", 4, 0x00, HcSm4ClassAtomic },
    { "atomic_iadd", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_imax", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_imin", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_umax", 3, 0x00, HcSm4ClassAtomic },
    { "atomic_umin", 3, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_alloc", 2, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_consume", 2, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_iadd", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_and", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_or", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_xor", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_exch", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_cmp_exch", 5, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_imax", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_imin", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_umax", 4, 0x00, HcSm4ClassAtomic },
    { "imm_atomic_umin", 4, 0x00, HcSm4ClassAtomic },
    { "sync", 0, 0x00, HcSm4ClassFlow },
    { "dadd", 3, 0x06, HcSm4ClassDouble },
    { "dmax", 3, 0x06, HcSm4ClassDouble },
    { "dmin", 3, 0x06, HcSm4ClassDouble },
    { "dmul", 3, 0x06, HcSm4ClassDouble },
    { "deq", 3, 0x00, HcSm4ClassDouble },
    { "dge", 3, 0x00, HcSm4ClassDouble },
    { "dlt", 3, 0x00, HcSm4ClassDouble },
    { "dne", 3, 0x00, HcSm4ClassDouble },
    { "dmov", 2, 0x02, HcSm4ClassDouble },
    { "dmovc", 4, 0x0C, HcSm4ClassDouble },
    { "dtof", 2, 0x02, HcSm4ClassDoubleToFloat },
    { "ftod", 2, 0x00, HcSm4ClassFloatToDouble },
    { "eval_snapped", 3, 0x02, HcSm4ClassFloat },
    { "eval_sample_index", 3, 0x02, HcSm4ClassFloat },
    { "eval_centroid", 2, 0x02, HcSm4ClassFloat },
    { "dcl_gsinstances", 0, 0x00, HcSm4ClassDeclaration },
    { "abort", 0, 0x00, HcSm4ClassDebug },
    { "debug_break", 0, 0x00, HcSm4ClassDebug },
    { "", 0, 0x00, HcSm4ClassFloat },
    { "ddiv", 3, 0x06, HcSm4ClassDouble },
    { "dfma", 4, 0x0E, HcSm4ClassDouble },
    { "drcp", 2, 0x02, HcSm4ClassDouble },
    { "msad", 4, 0x0E, HcSm4ClassUint },
    { "dtoi", 2, 0x00, HcSm4ClassDouble },
    { "dtou", 2, 0x00, HcSm4ClassDouble },
    { "itod", 2, 0x00, HcSm4ClassInt },
    { "utod", 2, 0x00, HcSm4ClassUint },
    { "", 0, 0x00, HcSm4ClassFloat },
    { "gather4_s", 5, 0x00, HcSm4ClassTexture },
    { "gather4_c_s", 6, 0x00, HcSm4ClassTexture },
    { "gather4_po_s", 6, 0x00, HcSm4ClassTexture },
    { "gather4_po_c_s", 7, 0x00, HcSm4ClassTexture },
    { "ld_s", 4, 0x00, HcSm4ClassTexture },
    { "ldms_s", 5, 0x00, HcSm4ClassTexture },
    { "ld_uav_typed_s", 4, 0x00, HcSm4ClassMemory },
    { "ld_raw_s", 4, 0x00, HcSm4ClassMemory },
    { "ld_structured_s", 5, 0x00, HcSm4ClassMemory },
    { "sample_l_s", 6, 0x00, HcSm4ClassTexture },
    { "sample_c_lz_s", 6, 0x00, HcSm4ClassTexture },
    { "sample_cl_s", 6, 0x00, HcSm4ClassTexture },
    { "sample_b_cl_s", 7, 0x00, HcSm4ClassTexture },
    { "sample_d_cl_s", 8, 0x00, HcSm4ClassTexture },
    { "sample_c_cl_s", 7, 0x00, HcSm4ClassTexture },
    { "check_access_fully_mapped", 2, 0x00, HcSm4ClassTexture },
    { "", 0, 0x00, HcSm4ClassFloat },
};

/* Custom data class that carries a shader message (printf style debug output) */
#define HC_SM4_CUSTOMDATA_MESSAGE 4

const HC_SM4_OPCODE_INFO*
HcSm4GetOpcodeInfo(
    _In_ UINT Opcode)
{
    if (Opcode >= HC_SM4_OPCODE_COUNT)
        return nullptr;

    return &HcSm4Opcodes[Opcode];
}

BOOL
HcSm4IsExecutable(
    _In_ const HC_SM4_INSTRUCTION* Instruction,
    _Out_opt_ BOOL* Phase)
{
    if (Phase != nullptr)
        *Phase = FALSE;

    switch (Instruction->Opcode)
    {
        case D3D10_SB_OPCODE_CUSTOMDATA:
            return Instruction->CustomClass == HC_SM4_CUSTOMDATA_MESSAGE;
        case D3D11_SB_OPCODE_HS_CONTROL_POINT_PHASE:
        case D3D11_SB_OPCODE_HS_FORK_PHASE:
        case D3D11_SB_OPCODE_HS_JOIN_PHASE:
            if (Phase != nullptr)
                *Phase = TRUE;
            return TRUE;
        default:
            return HcSm4Opcodes[Instruction->Opcode].Class != HcSm4ClassDeclaration;
    }
}

HRESULT
HcSm4Reader::Open(
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size)
{
    UINT Declared;

    Tokens = reinterpret_cast<const UINT*>(Chunk);
    Limit = Size / 4;
    if (Limit < 2)
        return E_FAIL;

    Version = Tokens[0];
    Declared = Tokens[1];
    End = std::min(Declared, Limit);
    Position = 2;
    return S_OK;
}

BOOL
HcSm4Reader::IsShaderModel51(VOID) const
{
    UINT Major = (Version >> 4) & 0xF;
    UINT Minor = Version & 0xF;

    return Major > 5 || (Major == 5 && Minor != 0);
}

BOOL
HcSm4Reader::Take(
    _Out_ UINT* Token)
{
    if (Position >= Limit)
    {
        *Token = 0;
        return FALSE;
    }

    *Token = Tokens[Position++];
    return TRUE;
}

BOOL
HcSm4Reader::Peek(
    _Out_ UINT* Token) const
{
    if (Position >= Limit)
    {
        *Token = 0;
        return FALSE;
    }

    *Token = Tokens[Position];
    return TRUE;
}

HRESULT
HcSm4Reader::ReadOperand(
    _Out_ HC_SM4_OPERAND* Operand)
{
    UINT Token;
    UINT ValueCount = 0;

    *Operand = HC_SM4_OPERAND();
    if (!Take(&Token))
        return E_FAIL;

    Operand->Type = (D3D10_SB_OPERAND_TYPE)((Token >> 12) & 0xFF);
    Operand->Components = (D3D10_SB_OPERAND_NUM_COMPONENTS)(Token & 3);
    if (Operand->Components == D3D10_SB_OPERAND_1_COMPONENT)
        ValueCount = 1;
    else if (Operand->Components == D3D10_SB_OPERAND_4_COMPONENT)
        ValueCount = 4;

    if (Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32 && Operand->Type != D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        if (Operand->Components == D3D10_SB_OPERAND_4_COMPONENT)
        {
            Operand->Selection = (D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE)((Token >> 2) & 3);
            switch (Operand->Selection)
            {
                case D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE:
                    Operand->Mask = (Token >> 4) & 0xF;
                    break;
                case D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE:
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        Operand->Swizzle[Lane] = (UCHAR)((Token >> (4 + 2 * Lane)) & 3);
                    break;
                case D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE:
                    Operand->Select = (Token >> 4) & 3;
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        Operand->Swizzle[Lane] = (UCHAR)Operand->Select;
                    break;
                default:
                    return E_FAIL;
            }
        }

        Operand->IndexCount = (Token >> 20) & 3;
        for (UINT Dim = 0; Dim < Operand->IndexCount; Dim++)
            Operand->Index[Dim].Representation = (D3D10_SB_OPERAND_INDEX_REPRESENTATION)((Token >> (22 + 3 * Dim)) & 3);
    }

    if (Token & 0x80000000)
    {
        UINT Extra;

        if (!Take(&Extra))
            return E_FAIL;

        if ((Extra & 0x3F) == D3D10_SB_EXTENDED_OPERAND_MODIFIER)
        {
            Operand->Modifier = (D3D10_SB_OPERAND_MODIFIER)((Extra >> 6) & 0xFF);
            Operand->MinPrecision = (Extra >> 14) & 7;
            Operand->NonUniform = (Extra >> 17) & 1;
        }
    }

    if (Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        for (UINT Lane = 0; Lane < ValueCount; Lane++)
        {
            if (!Take(&Operand->Immediate[Lane]))
                return E_FAIL;
        }
    }

    for (UINT Dim = 0; Dim < Operand->IndexCount; Dim++)
    {
        HC_SM4_INDEX* Index = &Operand->Index[Dim];
        UINT Low;
        UINT High;

        switch (Index->Representation)
        {
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32:
                if (!Take(&Low))
                    return E_FAIL;
                Index->Value = Low;
                Index->RelativeType = D3D10_SB_OPERAND_TYPE_IMMEDIATE32;
                break;
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64:
                if (!Take(&Low) || !Take(&High))
                    return E_FAIL;
                Index->Value = ((UINT64)High << 32) | Low;
                Index->RelativeType = D3D10_SB_OPERAND_TYPE_IMMEDIATE64;
                break;
            default:
            {
                HC_SM4_OPERAND Relative;
                HRESULT hr;

                if (Index->Representation == D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE)
                {
                    if (!Take(&Low))
                        return E_FAIL;
                    Index->Value = Low;
                }

                hr = ReadOperand(&Relative);
                if (FAILED(hr))
                    return hr;

                /* Only the register and its component matter for a relative index */
                Index->RelativeType = Relative.Type;
                Index->RelativeIndexCount = Relative.IndexCount;
                Index->RelativeIndex[0] = (UINT)Relative.Index[0].Value;
                Index->RelativeIndex[1] = (UINT)Relative.Index[1].Value;
                Index->RelativeComponent = Relative.Selection == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE ? Relative.Select : 0;
                Index->RelativeMinPrecision = Relative.MinPrecision;
                break;
            }
        }
    }

    return S_OK;
}

HRESULT
HcSm4Reader::ReadOperandsInto(
    _In_ UINT Start,
    _In_ UINT Stop,
    _In_ UINT Count,
    _Inout_ HC_SM4_MESSAGE* Message)
{
    UINT SavedPosition = Position;
    UINT SavedLimit = Limit;
    HRESULT hr = S_OK;

    Position = Start;
    Limit = Stop;
    Message->Arguments.resize(Count);
    for (UINT Arg = 0; Arg < Count && Position < Stop; Arg++)
    {
        hr = ReadOperand(&Message->Arguments[Arg]);
        if (FAILED(hr))
            break;
    }

    if (SUCCEEDED(hr) && Position != Stop)
        hr = E_FAIL;

    Position = SavedPosition;
    Limit = SavedLimit;
    return hr;
}

HRESULT
HcSm4Reader::Next(
    _Out_ HC_SM4_INSTRUCTION* Instruction)
{
    const HC_SM4_OPCODE_INFO* Info;
    UINT Start = Position;
    UINT Token;
    UINT Extra = 0;
    UINT Length;
    BOOL Sm51 = IsShaderModel51();
    HRESULT hr;

    *Instruction = HC_SM4_INSTRUCTION();
    if (!Take(&Token))
        return E_FAIL;

    Instruction->Opcode = (D3D10_SB_OPCODE_TYPE)(Token & 0x7FF);
    Instruction->PreciseMask = (Token >> 19) & 0xF;
    Instruction->Saturate = (Token & 0x2000) != 0;
    Length = (Token >> 24) & 0x7F;

    Info = HcSm4GetOpcodeInfo(Instruction->Opcode);
    if (Info == nullptr)
        return E_FAIL;

    Instruction->OperandCount = Info->OperandCount;

    if ((Token & 0x80000000) &&
        (Instruction->Opcode == D3D11_SB_OPCODE_DCL_FUNCTION_TABLE || Instruction->Opcode == D3D11_SB_OPCODE_DCL_INTERFACE))
    {
        /* These two use the extended bit to move their length into the next token */
        Instruction->ExtendedCount = 1;
        if (!Take(&Length))
            return E_FAIL;
    }
    else if (Token & 0x80000000)
    {
        BOOL More = TRUE;

        while (More && Instruction->ExtendedCount < HC_SM4_MAX_EXTENDED)
        {
            UINT Slot = Instruction->ExtendedCount++;

            if (!Take(&Extra))
                return E_FAIL;

            Instruction->Extended[Slot] = (D3D10_SB_EXTENDED_OPCODE_TYPE)(Extra & 0x3F);
            switch (Instruction->Extended[Slot])
            {
                case D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS:
                    for (UINT Coord = 0; Coord < 3; Coord++)
                    {
                        INT Offset = (Extra >> (9 + 4 * Coord)) & 0xF;

                        Instruction->TexelOffset[Coord] = (Offset & 8) ? Offset - 16 : Offset;
                    }
                    break;
                case D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM:
                    Instruction->ResourceDimension = (Extra >> 6) & 0x1F;
                    Instruction->ResourceStride = (Extra >> 11) & 0xFFF;
                    break;
                case D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE:
                    for (UINT Lane = 0; Lane < 4; Lane++)
                        Instruction->ResourceReturn[Lane] = (Extra >> (6 + 4 * Lane)) & 0xF;
                    break;
                default:
                    break;
            }

            More = (Extra & 0x80000000) != 0;
        }
    }

    switch (Instruction->Opcode)
    {
        case D3D10_SB_OPCODE_BREAKC:
        case D3D10_SB_OPCODE_CONTINUEC:
        case D3D10_SB_OPCODE_DISCARD:
        case D3D10_SB_OPCODE_IF:
        case D3D10_SB_OPCODE_RETC:
            Instruction->NonZero = (Token >> 18) & 1;
            hr = ReadOperand(&Instruction->Operand[0]);
            break;

        case D3D10_SB_OPCODE_CALLC:
            Instruction->NonZero = (Token >> 18) & 1;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr))
                hr = ReadOperand(&Instruction->Operand[1]);
            break;

        case D3D10_SB_OPCODE_CUSTOMDATA:
        {
            UINT Total;

            Instruction->CustomClass = Token >> 11;
            Instruction->PreciseMask = 0;
            Instruction->Saturate = FALSE;
            Instruction->OperandCount = 0;
            if (!Peek(&Total))
                return E_FAIL;

            Length = Total < 2 ? 2 : Total;
            if (Total >= 2)
            {
                if (Start + Total > Limit || Start + Total < Start)
                    return E_FAIL;

                Instruction->Data.assign(Tokens + Start + 2, Tokens + Start + Total);
                if (Instruction->CustomClass == D3D10_SB_CUSTOMDATA_COMMENT && !Instruction->Data.empty())
                    Instruction->Data.back() &= 0x00FFFFFF;
                else if (Instruction->CustomClass == HC_SM4_CUSTOMDATA_MESSAGE)
                {
                    const UINT* Block = Tokens + Start + 2;
                    UINT Words = Total - 2;
                    HC_SM4_MESSAGE* Message = &Instruction->Message;

                    if (Words >= 6)
                    {
                        UINT ArgTokens = Block[4];
                        UINT ArgCount = Block[3];
                        UINT TextWords = (UINT)(((UINT64)Block[2] + 4) >> 2);

                        if (ArgTokens < 0x10000 && ArgCount < 0x1000 && TextWords < 0x10000 && Words >= ArgTokens + TextWords + 5)
                        {
                            UINT First = Start + 2 + 5;
                            UINT Text = First + ArgTokens;

                            if (SUCCEEDED(ReadOperandsInto(First, Text, ArgCount, Message)))
                            {
                                Message->Type = Block[0];
                                Message->Format = Block[1];
                                Message->Text = reinterpret_cast<const char*>(Tokens + Text);
                                Message->ArgumentCount = ArgCount;
                                Instruction->HasMessage = TRUE;
                            }
                        }
                    }
                }
            }
            hr = S_OK;
            break;
        }

        case D3D10_SB_OPCODE_RESINFO:
            Instruction->Value = (Token >> 11) & 3;
            hr = S_OK;
            for (UINT Slot = 0; Slot < 3 && SUCCEEDED(hr); Slot++)
                hr = ReadOperand(&Instruction->Operand[Slot]);
            break;

        case D3D10_SB_OPCODE_DCL_RESOURCE:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_TYPED:
            Instruction->Dimension = (Token >> 11) & 0x1F;
            if (Instruction->Opcode == D3D10_SB_OPCODE_DCL_RESOURCE)
                Instruction->SampleCount = (Token >> 16) & 0x7F;
            else
                Instruction->Flags = Token & 0x830000;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (FAILED(hr))
                break;
            if (!Take(&Extra))
                return E_FAIL;
            for (UINT Lane = 0; Lane < 4; Lane++)
                Instruction->ReturnType[Lane] = (Extra >> (4 * Lane)) & 0xF;
            if (Sm51 && !Take(&Instruction->Space))
                return E_FAIL;
            break;

        case D3D10_SB_OPCODE_DCL_CONSTANT_BUFFER:
            Instruction->Value = (Token >> 11) & 1;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (FAILED(hr))
                break;
            if (Sm51)
            {
                if (!Take(&Instruction->Count) || !Take(&Instruction->Space))
                    return E_FAIL;
            }
            else
            {
                Instruction->Count = (UINT)Instruction->Operand[0].Index[1].Value;
            }
            break;

        case D3D10_SB_OPCODE_DCL_SAMPLER:
        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_RAW:
            if (Instruction->Opcode == D3D10_SB_OPCODE_DCL_SAMPLER)
                Instruction->Value = (Token >> 11) & 0xF;
            else
                Instruction->Flags = Token & 0x830000;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr) && Sm51 && !Take(&Instruction->Space))
                return E_FAIL;
            break;

        case D3D10_SB_OPCODE_DCL_INDEX_RANGE:
        case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_RAW:
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr) && !Peek(&Instruction->Value))
                return E_FAIL;
            break;

        case D3D10_SB_OPCODE_DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY:
        case D3D10_SB_OPCODE_DCL_GS_INPUT_PRIMITIVE:
        case D3D11_SB_OPCODE_DCL_INPUT_CONTROL_POINT_COUNT:
        case D3D11_SB_OPCODE_DCL_OUTPUT_CONTROL_POINT_COUNT:
            Instruction->Value = (Token >> 11) & 0x3F;
            hr = S_OK;
            break;

        case D3D10_SB_OPCODE_DCL_MAX_OUTPUT_VERTEX_COUNT:
        case D3D10_SB_OPCODE_DCL_TEMPS:
        case D3D11_SB_OPCODE_DCL_HS_MAX_TESSFACTOR:
        case D3D11_SB_OPCODE_DCL_HS_FORK_PHASE_INSTANCE_COUNT:
        case D3D11_SB_OPCODE_DCL_HS_JOIN_PHASE_INSTANCE_COUNT:
        case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:
        case D3D11_SB_OPCODE_DCL_FUNCTION_BODY:
            if (!Peek(&Instruction->Value))
                return E_FAIL;
            hr = S_OK;
            break;

        case D3D10_SB_OPCODE_DCL_INPUT:
        case D3D10_SB_OPCODE_DCL_OUTPUT:
        case D3D11_SB_OPCODE_DCL_STREAM:
            hr = ReadOperand(&Instruction->Operand[0]);
            break;

        case D3D10_SB_OPCODE_DCL_INPUT_SGV:
        case D3D10_SB_OPCODE_DCL_INPUT_SIV:
        case D3D10_SB_OPCODE_DCL_OUTPUT_SGV:
        case D3D10_SB_OPCODE_DCL_OUTPUT_SIV:
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr) && !Peek(&Extra))
                return E_FAIL;
            Instruction->Name = Extra & 0xFFFF;
            break;

        case D3D10_SB_OPCODE_DCL_INPUT_PS:
            Instruction->Interpolation = (Token >> 11) & 0xF;
            hr = ReadOperand(&Instruction->Operand[0]);
            break;

        case D3D10_SB_OPCODE_DCL_INPUT_PS_SGV:
        case D3D10_SB_OPCODE_DCL_INPUT_PS_SIV:
            Instruction->Interpolation = (Token >> 11) & 0xF;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr) && !Peek(&Extra))
                return E_FAIL;
            Instruction->Name = Extra & 0xFFFF;
            break;

        case D3D10_SB_OPCODE_DCL_INDEXABLE_TEMP:
        {
            UINT Components;

            if (!Take(&Instruction->Register) || !Take(&Instruction->Count) || !Peek(&Components))
                return E_FAIL;

            /* Stored as the number of components the array declares */
            Instruction->Value = Components >= 4 ? 4 : (Components == 0 ? 1 : Components);
            hr = S_OK;
            break;
        }

        case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:
            Instruction->Flags = Token & 0xFFF800;
            hr = S_OK;
            break;

        case D3D10_1_SB_OPCODE_SAMPLE_INFO:
            Instruction->Value = (Token >> 11) & 3;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr))
                hr = ReadOperand(&Instruction->Operand[1]);
            break;

        case D3D11_SB_OPCODE_INTERFACE_CALL:
            if (!Take(&Instruction->Value))
                return E_FAIL;
            hr = ReadOperand(&Instruction->Operand[0]);
            break;

        case D3D11_SB_OPCODE_DCL_FUNCTION_TABLE:
            if (!Take(&Instruction->Value) || !Take(&Instruction->Count))
                return E_FAIL;
            if ((UINT64)Position + Instruction->Count > Limit)
                return E_FAIL;
            Instruction->Data.assign(Tokens + Position, Tokens + Position + Instruction->Count);
            hr = S_OK;
            break;

        case D3D11_SB_OPCODE_DCL_INTERFACE:
            Instruction->Dynamic = (Token & 0x800) != 0;
            if (!Take(&Extra))
                return E_FAIL;
            Instruction->Value = Extra & 0xFFFF;
            if (!Take(&Instruction->Count) || !Take(&Extra))
                return E_FAIL;
            Instruction->ArrayLength = Extra >> 16;
            Extra &= 0xFFFF;
            if ((UINT64)Position + Extra > Limit)
                return E_FAIL;
            Instruction->Data.assign(Tokens + Position, Tokens + Position + Extra);
            hr = S_OK;
            break;

        case D3D11_SB_OPCODE_DCL_TESS_DOMAIN:
            Instruction->Value = (Token >> 11) & 3;
            hr = S_OK;
            break;

        case D3D11_SB_OPCODE_DCL_TESS_PARTITIONING:
        case D3D11_SB_OPCODE_DCL_TESS_OUTPUT_PRIMITIVE:
            Instruction->Value = (Token >> 11) & 7;
            hr = S_OK;
            break;

        case D3D11_SB_OPCODE_DCL_THREAD_GROUP:
            for (UINT Axis = 0; Axis < 3; Axis++)
            {
                BOOL Ok = Axis < 2 ? Take(&Instruction->ThreadGroup[Axis]) : Peek(&Instruction->ThreadGroup[Axis]);

                if (!Ok)
                    return E_FAIL;
            }
            hr = S_OK;
            break;

        case D3D11_SB_OPCODE_DCL_UNORDERED_ACCESS_VIEW_STRUCTURED:
            Instruction->Flags = Token & 0x830000;
            hr = ReadOperand(&Instruction->Operand[0]);
            if (FAILED(hr))
                break;
            if (!Take(&Instruction->Stride))
                return E_FAIL;
            if (Sm51 && !Take(&Instruction->Space))
                return E_FAIL;
            break;

        case D3D11_SB_OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_STRUCTURED:
            hr = ReadOperand(&Instruction->Operand[0]);
            if (FAILED(hr))
                break;
            if (!Take(&Instruction->Stride) || !Peek(&Instruction->Count))
                return E_FAIL;
            break;

        case D3D11_SB_OPCODE_DCL_RESOURCE_RAW:
            hr = ReadOperand(&Instruction->Operand[0]);
            if (SUCCEEDED(hr) && Sm51 && !Peek(&Instruction->Space))
                return E_FAIL;
            break;

        case D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED:
            hr = ReadOperand(&Instruction->Operand[0]);
            if (FAILED(hr))
                break;
            if (!Take(&Instruction->Stride))
                return E_FAIL;
            if (Sm51 && !Take(&Instruction->Space))
                return E_FAIL;
            break;

        case D3D11_SB_OPCODE_SYNC:
            Instruction->SyncThreads = (Token & 0x800) != 0;
            Instruction->SyncGroupMemory = (Token & 0x1000) != 0;
            Instruction->SyncGroupUav = (Token & 0x2000) != 0;
            Instruction->SyncGlobalUav = (Token & 0x4000) != 0;
            hr = S_OK;
            break;

        default:
            hr = S_OK;
            for (UINT Slot = 0; Slot < Instruction->OperandCount && SUCCEEDED(hr); Slot++)
                hr = ReadOperand(&Instruction->Operand[Slot]);
            break;
    }

    if (FAILED(hr))
        return hr;

    if (Length == 0)
        return E_FAIL;

    Instruction->Length = Length;
    Position = Start + Length;
    return S_OK;
}
