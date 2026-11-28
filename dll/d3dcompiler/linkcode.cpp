/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Instruction decoding and encoding for the linker
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "linker.hpp"

/* Per opcode: flags, destination count, resource operand, operand count, then read rule, count and flags per operand */
static const HC_LINK_OPCODE_RULE HcLinkRules[HC_SM4_OPCODE_COUNT] =
{
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* add */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* and */
    { 0x02, 0, 255, 0, {} }, /* break */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* breakc */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* call */
    { 0x02, 0, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* callc */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* case */
    { 0x02, 0, 255, 0, {} }, /* continue */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* continuec */
    { 0x02, 0, 255, 0, {} }, /* cut */
    { 0x02, 0, 255, 0, {} }, /* default */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rtx */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rty */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* discard */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* div */
    { 0x00, 1, 255, 3, { { 0, 0, 0x00 }, { 2, 2, 0x00 }, { 2, 2, 0x00 } } }, /* dp2 */
    { 0x00, 1, 255, 3, { { 0, 0, 0x00 }, { 2, 3, 0x00 }, { 2, 3, 0x00 } } }, /* dp3 */
    { 0x00, 1, 255, 3, { { 0, 0, 0x00 }, { 2, 4, 0x00 }, { 2, 4, 0x00 } } }, /* dp4 */
    { 0x02, 0, 255, 0, {} }, /* else */
    { 0x02, 0, 255, 0, {} }, /* emit */
    { 0x02, 0, 255, 0, {} }, /* emit_then_cut */
    { 0x02, 0, 255, 0, {} }, /* endif */
    { 0x02, 0, 255, 0, {} }, /* endloop */
    { 0x02, 0, 255, 0, {} }, /* endswitch */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* eq */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* exp */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* frc */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ftoi */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ftou */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ge */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* iadd */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* if */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ieq */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ige */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ilt */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* imad */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* imax */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* imin */
    { 0x22, 2, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* imul */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ine */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ineg */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ishl */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ishr */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* itof */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* label */
    { 0x48, 1, 2, 3, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld */
    { 0x08, 1, 2, 4, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x00 } } }, /* ldms */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* log */
    { 0x02, 0, 255, 0, {} }, /* loop */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* lt */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* mad */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* min */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* max */
    { 0x01, 0, 255, 0, {} }, /*  */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* mov */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* movc */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* mul */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ne */
    { 0x02, 0, 255, 0, {} }, /* nop */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* not */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* or */
    { 0x22, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* resinfo */
    { 0x02, 0, 255, 0, {} }, /* ret */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* retc */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* round_ne */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* round_ni */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* round_pi */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* round_z */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* rsq */
    { 0x08, 1, 2, 4, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* sample */
    { 0x08, 1, 2, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x0C }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_c */
    { 0x08, 1, 2, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x0C }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_c_lz */
    { 0x08, 1, 2, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_l */
    { 0x08, 1, 2, 6, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 1, 0, 0x00 }, { 1, 0, 0x00 } } }, /* sample_d */
    { 0x08, 1, 2, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_b */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* sqrt */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* switch */
    { 0x22, 2, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* sincos */
    { 0x22, 2, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* udiv */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ult */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* uge */
    { 0x22, 2, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* umul */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* umad */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* umax */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* umin */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ushr */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* utof */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* xor */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_resource */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_constantbuffer */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_sampler */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_indexrange */
    { 0x01, 0, 255, 0, {} }, /* dcl_outputtopology */
    { 0x01, 0, 255, 0, {} }, /* dcl_inputprimitive */
    { 0x01, 0, 255, 0, {} }, /* dcl_maxout */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input_sgv */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input_siv */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input_ps */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input_ps_sgv */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_input_ps_siv */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_output */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_output_sgv */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_output_siv */
    { 0x01, 0, 255, 0, {} }, /* dcl_temps */
    { 0x01, 0, 255, 0, {} }, /* dcl_indexableTemp */
    { 0x01, 0, 255, 0, {} }, /* dcl_globalFlags */
    { 0x02, 0, 255, 0, {} }, /* jmp */
    { 0x08, 1, 2, 4, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* lod */
    { 0x08, 1, 2, 4, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* gather4 */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* samplepos */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* sampleinfo */
    { 0x02, 0, 255, 0, {} }, /*  */
    { 0x01, 0, 255, 0, {} }, /* hs_decls */
    { 0x01, 0, 255, 0, {} }, /* hs_control_point_phase */
    { 0x01, 0, 255, 0, {} }, /* hs_fork_phase */
    { 0x01, 0, 255, 0, {} }, /* hs_join_phase */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* emit_stream */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* cut_stream */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* emit_then_cut_stream */
    { 0x02, 0, 255, 1, { { 0, 0, 0x00 } } }, /* fcall */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* bufinfo */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rtx_coarse */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rtx_fine */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rty_coarse */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* deriv_rty_fine */
    { 0x08, 1, 2, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* gather4_c */
    { 0x08, 1, 3, 5, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* gather4_po */
    { 0x08, 1, 3, 6, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* gather4_po_c */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* rcp */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* f32tof16 */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* f16tof32 */
    { 0x22, 2, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* uaddc */
    { 0x22, 2, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* usubb */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* countbits */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* firstbit_hi */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* firstbit_lo */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* firstbit_shi */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ubfe */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* ibfe */
    { 0x02, 1, 255, 5, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* bfi */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* bfrev */
    { 0x32, 2, 255, 5, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* swapc */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_stream */
    { 0x01, 0, 255, 0, {} }, /* dcl_function_body */
    { 0x01, 0, 255, 0, {} }, /* dcl_function_table */
    { 0x01, 0, 255, 0, {} }, /* dcl_interface */
    { 0x01, 0, 255, 0, {} }, /* dcl_input_control_point_count */
    { 0x01, 0, 255, 0, {} }, /* dcl_output_control_point_count */
    { 0x01, 0, 255, 0, {} }, /* dcl_tessellator_domain */
    { 0x01, 0, 255, 0, {} }, /* dcl_tessellator_partitioning */
    { 0x01, 0, 255, 0, {} }, /* dcl_tessellator_output_primitive */
    { 0x01, 0, 255, 0, {} }, /* dcl_hs_max_tessfactor */
    { 0x01, 0, 255, 0, {} }, /* dcl_hs_fork_phase_instance_count */
    { 0x01, 0, 255, 0, {} }, /* dcl_hs_join_phase_instance_count */
    { 0x01, 0, 255, 0, {} }, /* dcl_thread_group */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_uav_typed */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_uav_raw */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_uav_structured */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_tgsm_raw */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_tgsm_structured */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_resource_raw */
    { 0x01, 0, 255, 1, { { 0, 0, 0x00 } } }, /* dcl_resource_structured */
    { 0x08, 1, 2, 3, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld_uav_typed */
    { 0x08, 1, 0, 3, { { 0, 0, 0x0C }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* store_uav_typed */
    { 0x08, 1, 2, 3, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld_raw */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* store_raw */
    { 0x08, 1, 3, 4, { { 0, 0, 0x00 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 } } }, /* ld_structured */
    { 0x08, 1, 0, 4, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* store_structured */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_and */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_or */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_xor */
    { 0x08, 1, 0, 4, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* atomic_cmp_store */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_iadd */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_imax */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_imin */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_umax */
    { 0x08, 1, 0, 3, { { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* atomic_umin */
    { 0x08, 1, 1, 2, { { 0, 0, 0x00 }, { 0, 0, 0x08 } } }, /* imm_atomic_alloc */
    { 0x08, 1, 1, 2, { { 0, 0, 0x00 }, { 0, 0, 0x08 } } }, /* imm_atomic_consume */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_iadd */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_and */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_or */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_xor */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_exch */
    { 0x08, 2, 1, 5, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* imm_atomic_cmp_exch */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_imax */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_imin */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_umax */
    { 0x08, 2, 1, 4, { { 0, 0, 0x02 }, { 0, 0, 0x08 }, { 1, 0, 0x20 }, { 0, 0, 0x00 } } }, /* imm_atomic_umin */
    { 0x02, 0, 255, 0, {} }, /* sync */
    { 0x06, 1, 255, 3, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dadd */
    { 0x06, 1, 255, 3, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dmax */
    { 0x06, 1, 255, 3, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dmin */
    { 0x06, 1, 255, 3, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dmul */
    { 0x04, 1, 255, 3, { { 0, 0, 0x00 }, { 3, 0, 0x01 }, { 3, 0, 0x01 } } }, /* deq */
    { 0x04, 1, 255, 3, { { 0, 0, 0x00 }, { 3, 0, 0x01 }, { 3, 0, 0x01 } } }, /* dge */
    { 0x04, 1, 255, 3, { { 0, 0, 0x00 }, { 3, 0, 0x01 }, { 3, 0, 0x01 } } }, /* dlt */
    { 0x04, 1, 255, 3, { { 0, 0, 0x00 }, { 3, 0, 0x01 }, { 3, 0, 0x01 } } }, /* dne */
    { 0x06, 1, 255, 2, { { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dmov */
    { 0x06, 1, 255, 4, { { 0, 0, 0x01 }, { 4, 0, 0x00 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dmovc */
    { 0x04, 1, 255, 2, { { 0, 0, 0x00 }, { 3, 0, 0x01 } } }, /* dtof */
    { 0x04, 1, 255, 2, { { 0, 0, 0x01 }, { 4, 0, 0x00 } } }, /* ftod */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* eval_snapped */
    { 0x02, 1, 255, 3, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* eval_sample_index */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* eval_centroid */
    { 0x01, 0, 255, 0, {} }, /* dcl_gsinstances */
    { 0x02, 0, 255, 0, {} }, /* abort */
    { 0x02, 0, 255, 0, {} }, /* debug_break */
    { 0x02, 0, 255, 0, {} }, /*  */
    { 0x06, 1, 255, 3, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* ddiv */
    { 0x06, 1, 255, 4, { { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* dfma */
    { 0x06, 1, 255, 2, { { 0, 0, 0x01 }, { 0, 0, 0x01 } } }, /* drcp */
    { 0x02, 1, 255, 4, { { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* msad */
    { 0x04, 1, 255, 2, { { 0, 0, 0x00 }, { 3, 0, 0x01 } } }, /* dtoi */
    { 0x04, 1, 255, 2, { { 0, 0, 0x00 }, { 3, 0, 0x01 } } }, /* dtou */
    { 0x04, 1, 255, 2, { { 0, 0, 0x01 }, { 4, 0, 0x00 } } }, /* itod */
    { 0x04, 1, 255, 2, { { 0, 0, 0x01 }, { 4, 0, 0x00 } } }, /* utod */
    { 0x02, 0, 255, 0, {} }, /*  */
    { 0x08, 2, 3, 5, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* gather4_s */
    { 0x08, 2, 3, 6, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* gather4_c_s */
    { 0x08, 2, 4, 6, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 }, { 0, 0, 0x14 } } }, /* gather4_po_s */
    { 0x08, 2, 4, 7, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* gather4_po_c_s */
    { 0x08, 2, 3, 4, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld_s */
    { 0x08, 2, 3, 5, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x00 } } }, /* ldms_s */
    { 0x08, 2, 3, 4, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld_uav_typed_s */
    { 0x08, 2, 3, 4, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 } } }, /* ld_raw_s */
    { 0x08, 2, 4, 5, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x00 }, { 0, 0, 0x08 } } }, /* ld_structured_s */
    { 0x08, 2, 3, 6, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_l_s */
    { 0x08, 2, 3, 6, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_c_lz_s */
    { 0x08, 2, 3, 6, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 } } }, /* sample_cl_s */
    { 0x08, 2, 3, 7, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* sample_b_cl_s */
    { 0x08, 2, 3, 8, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 }, { 1, 0, 0x00 }, { 1, 0, 0x00 } } }, /* sample_d_cl_s */
    { 0x08, 2, 3, 7, { { 0, 0, 0x00 }, { 0, 0, 0x02 }, { 1, 0, 0x20 }, { 0, 0, 0x08 }, { 0, 0, 0x14 }, { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* sample_c_cl_s */
    { 0x02, 1, 255, 2, { { 0, 0, 0x00 }, { 0, 0, 0x00 } } }, /* check_access_fully_mapped */
    { 0x02, 0, 255, 0, {} }, /*  */
};

/* Masks with the low N components set */
static const UCHAR HcLinkLowMasks[5] = { 0x0, 0x1, 0x3, 0x7, 0xF };

const HC_LINK_OPCODE_RULE*
HcLinkGetRule(
    _In_ UINT Opcode)
{
    if (Opcode >= HC_SM4_OPCODE_COUNT)
        return nullptr;
    return &HcLinkRules[Opcode];
}

UINT
HcLinkLowMask(
    _In_ UINT Count)
{
    return Count < 5 ? HcLinkLowMasks[Count] : 0;
}

UINT
HcLinkCoordinateMask(
    _In_ UINT Dimension)
{
    switch (Dimension)
    {
        case D3D10_SB_RESOURCE_DIMENSION_UNKNOWN:
        case D3D10_SB_RESOURCE_DIMENSION_BUFFER:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE1D:
        case D3D11_SB_RESOURCE_DIMENSION_RAW_BUFFER:
        case D3D11_SB_RESOURCE_DIMENSION_STRUCTURED_BUFFER:
            return 0x1;
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2D:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMS:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE1DARRAY:
            return 0x3;
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE3D:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBE:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DARRAY:
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURE2DMSARRAY:
            return 0x7;
        case D3D10_SB_RESOURCE_DIMENSION_TEXTURECUBEARRAY:
            return 0xF;
    }

    return 0;
}

VOID
HC_LINK_OPND::SetMinPrecision(
    _In_ UINT Precision)
{
    if (!Extended)
    {
        if (Precision == 0)
            return;
        Extended = TRUE;
        ExtendedToken = D3D10_SB_EXTENDED_OPERAND_MODIFIER;
    }

    ExtendedToken = (ExtendedToken & ~(7u << 14)) | (Precision << 14);
}

/* Reads one operand starting at Tokens[*Position] */
static HRESULT
HcLinkDecodeOperand(
    _In_reads_(Length) const UINT* Tokens,
    _In_ UINT Length,
    _Inout_ UINT* Position,
    _Out_ HC_LINK_OPND* Operand)
{
    UINT Token;

    if (*Position >= Length)
        return E_FAIL;

    Token = Tokens[(*Position)++];
    Operand->Type = (Token >> 12) & 0xFF;
    Operand->Components = Token & 3;
    Operand->Selection = D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE;
    Operand->Mask = 0;
    Operand->Select = 0;
    ZeroMemory(Operand->Swizzle, sizeof(Operand->Swizzle));
    if (Operand->Components == D3D10_SB_OPERAND_4_COMPONENT)
    {
        Operand->Selection = (Token >> 2) & 3;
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
                break;
        }
    }

    Operand->Extended = (Token & 0x80000000) != 0;
    if (Operand->Extended)
    {
        if (*Position >= Length)
            return E_FAIL;
        Operand->ExtendedToken = Tokens[(*Position)++];
        if (Operand->ExtendedToken & 0x80000000)
            return E_FAIL;
    }

    if (Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
    {
        UINT Count = Operand->Components == D3D10_SB_OPERAND_4_COMPONENT ? 4 : 1;

        if (Operand->Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64)
            Count *= 2;
        if (*Position + Count > Length)
            return E_FAIL;
        Operand->ImmediateCount = Count;
        memcpy(Operand->Immediate, &Tokens[*Position], Count * sizeof(UINT));
        *Position += Count;
        Operand->IndexCount = 0;
        return S_OK;
    }

    Operand->IndexCount = (Token >> 20) & 3;
    for (UINT Dim = 0; Dim < Operand->IndexCount; Dim++)
    {
        HC_LINK_INDEX* Index = &Operand->Index[Dim];
        HRESULT hr;

        Index->Representation = (Token >> (22 + 3 * Dim)) & 7;
        Index->Value = 0;
        Index->Relative.reset();
        switch (Index->Representation)
        {
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE:
                if (*Position >= Length)
                    return E_FAIL;
                Index->Value = Tokens[(*Position)++];
                break;
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64_PLUS_RELATIVE:
                if (*Position + 2 > Length)
                    return E_FAIL;
                Index->Value = Tokens[*Position] | ((UINT64)Tokens[*Position + 1] << 32);
                *Position += 2;
                break;
            case D3D10_SB_OPERAND_INDEX_RELATIVE:
                break;
            default:
                return E_FAIL;
        }

        if (Index->Representation >= D3D10_SB_OPERAND_INDEX_RELATIVE)
        {
            Index->Relative = std::make_shared<HC_LINK_OPND>();
            hr = HcLinkDecodeOperand(Tokens, Length, Position, Index->Relative.get());
            if (FAILED(hr))
                return hr;
        }
    }

    return S_OK;
}

HRESULT
HcLinkDecode(
    _In_reads_(Length) const UINT* Tokens,
    _In_ UINT Length,
    _Out_ HC_LINK_SM4* Instruction)
{
    const HC_LINK_OPCODE_RULE* Rule;
    UINT Position = 1;
    UINT Token;

    *Instruction = HC_LINK_SM4();
    if (Length == 0)
        return E_FAIL;

    Token = Tokens[0];
    Instruction->Opcode = Token & 0x7FF;
    Instruction->Controls = Token & 0x00FFF800;
    Rule = HcLinkGetRule(Instruction->Opcode);
    if (Rule == nullptr)
        return E_FAIL;

    while (Token & 0x80000000)
    {
        if (Position >= Length)
            return E_FAIL;
        Token = Tokens[Position++];
        Instruction->Extended.push_back(Token & 0x7FFFFFFF);
    }

    if (Instruction->Opcode == D3D11_SB_OPCODE_INTERFACE_CALL)
    {
        if (Position >= Length)
            return E_FAIL;
        Instruction->Prefix.push_back(Tokens[Position++]);
    }

    Instruction->Operands.resize(Rule->OperandCount);
    for (UINT Index = 0; Index < Rule->OperandCount; Index++)
    {
        HRESULT hr = HcLinkDecodeOperand(Tokens, Length, &Position, &Instruction->Operands[Index]);

        if (FAILED(hr))
            return hr;
    }

    return Position == Length ? S_OK : E_FAIL;
}

VOID
HcLinkEncodeOperand(
    _In_ const HC_LINK_OPND& Operand,
    _Inout_ std::vector<UINT>* Code)
{
    BOOL Immediate = Operand.Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE32 || Operand.Type == D3D10_SB_OPERAND_TYPE_IMMEDIATE64;
    UINT Token = Operand.Components | (Operand.Type << 12);

    if (Operand.Components == D3D10_SB_OPERAND_4_COMPONENT)
    {
        Token |= Operand.Selection << 2;
        switch (Operand.Selection)
        {
            case D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE:
                Token |= (Operand.Mask & 0xF) << 4;
                break;
            case D3D10_SB_OPERAND_4_COMPONENT_SWIZZLE_MODE:
                for (UINT Lane = 0; Lane < 4; Lane++)
                    Token |= (Operand.Swizzle[Lane] & 3u) << (4 + 2 * Lane);
                break;
            default:
                Token |= (Operand.Select & 3) << 4;
                break;
        }
    }

    if (!Immediate)
    {
        Token |= Operand.IndexCount << 20;
        for (UINT Dim = 0; Dim < Operand.IndexCount; Dim++)
            Token |= Operand.Index[Dim].Representation << (22 + 3 * Dim);
    }

    if (Operand.Extended)
        Token |= 0x80000000;

    Code->push_back(Token);
    if (Operand.Extended)
        Code->push_back(Operand.ExtendedToken & 0x7FFFFFFF);

    if (Immediate)
    {
        for (UINT Lane = 0; Lane < Operand.ImmediateCount; Lane++)
            Code->push_back(Operand.Immediate[Lane]);
        return;
    }

    for (UINT Dim = 0; Dim < Operand.IndexCount; Dim++)
    {
        const HC_LINK_INDEX& Index = Operand.Index[Dim];

        switch (Index.Representation)
        {
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE32_PLUS_RELATIVE:
                Code->push_back((UINT)Index.Value);
                break;
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64:
            case D3D10_SB_OPERAND_INDEX_IMMEDIATE64_PLUS_RELATIVE:
                Code->push_back((UINT)Index.Value);
                Code->push_back((UINT)(Index.Value >> 32));
                break;
        }

        if (Index.Representation >= D3D10_SB_OPERAND_INDEX_RELATIVE && Index.Relative)
            HcLinkEncodeOperand(*Index.Relative, Code);
    }
}

VOID
HcLinkEncode(
    _In_ const HC_LINK_SM4& Instruction,
    _Inout_ std::vector<UINT>* Code)
{
    UINT Start = (UINT)Code->size();

    Code->push_back(Instruction.Opcode | Instruction.Controls | (Instruction.Extended.empty() ? 0 : 0x80000000));
    for (UINT Index = 0; Index < Instruction.Extended.size(); Index++)
    {
        UINT Token = Instruction.Extended[Index];

        if (Index + 1 < Instruction.Extended.size())
            Token |= 0x80000000;
        Code->push_back(Token);
    }

    Code->insert(Code->end(), Instruction.Prefix.begin(), Instruction.Prefix.end());
    for (const HC_LINK_OPND& Operand : Instruction.Operands)
        HcLinkEncodeOperand(Operand, Code);

    (*Code)[Start] |= ENCODE_D3D10_SB_TOKENIZED_INSTRUCTION_LENGTH((UINT)Code->size() - Start);
}
