/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Signature checks between the shader stages a pass sets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "effectgen.hpp"

#include <d3d11TokenizedProgramFormat.hpp>

/* Pipeline stages a pass can set, in the order fxc names them */
enum HC_FX_STAGE
{
    HcFxStageVertex,
    HcFxStageGeometry,
    HcFxStagePixel,
    HcFxStageHull,
    HcFxStageDomain,
    HcFxStageCount,
};

static const PCSTR HcFxStageNames[HcFxStageCount] = {
    "VertexShader", "GeometryShader", "PixelShader", "HullShader", "DomainShader",
};

static const UINT HcFxStageStates[HcFxStageCount] = { 6, 8, 7, 56, 57 };

/* Producer and consumer of each link; links with the same producer are tried in order and the first
   consumer that is set hides the later ones */
static const struct
{
    HC_FX_STAGE From;
    HC_FX_STAGE To;
} HcFxLinks[] = {
    { HcFxStageVertex, HcFxStageHull },
    { HcFxStageVertex, HcFxStageGeometry },
    { HcFxStageVertex, HcFxStagePixel },
    { HcFxStageHull, HcFxStageDomain },
    { HcFxStageDomain, HcFxStageGeometry },
    { HcFxStageDomain, HcFxStagePixel },
    { HcFxStageGeometry, HcFxStagePixel },
};

#define HC_FX_LINK_GEOMETRY_PIXEL 6

/* Signatures of one candidate shader of a stage */
struct HC_FX_SIGNATURES
{
    const BYTE* Output = nullptr;
    UINT OutputSize = 0;
    /* 24 for OSGN, 28 for OSG5 whose elements start with the stream */
    UINT Stride = 24;
    UINT Skip = 0;
    const BYTE* Input = nullptr;
    UINT InputSize = 0;
    UINT Stream = 0;
};

/* Linkage of every producer candidate with every consumer candidate */
enum HC_FX_LINKAGE
{
    HcFxLinkAll,
    HcFxLinkSome,
    HcFxLinkNone,
};

static BOOL
HcFxSignatureString(
    _In_reads_bytes_(Size) const BYTE* Chunk,
    _In_ UINT Size,
    _In_ UINT Offset,
    _Out_ PCSTR* Text)
{
    *Text = nullptr;
    if (Offset >= Size || memchr(Chunk + Offset, 0, Size - Offset) == nullptr)
        return FALSE;
    *Text = (PCSTR)Chunk + Offset;
    return TRUE;
}

/* Compares the outputs of one shader with the inputs of the next; FALSE when the chunks are malformed */
BOOL
HcFxBuilder::SignaturesLink(
    _In_ const HC_FX_SIGNATURES& From,
    _In_ const HC_FX_SIGNATURES& To,
    _In_ UINT Link,
    _Out_ BOOL* Compatible)
{
    UINT OutCount;
    UINT InCount;
    const BYTE* OutElements;
    const BYTE* InElements;

    *Compatible = TRUE;
    if (From.OutputSize < 8 || To.InputSize < 8)
        return FALSE;

    OutCount = HcReadUint(From.Output);
    InCount = HcReadUint(To.Input);
    OutElements = From.Output + HcReadUint(From.Output + 4);
    InElements = To.Input + HcReadUint(To.Input + 4);
    if (OutElements + (UINT64)OutCount * From.Stride > From.Output + From.OutputSize ||
        InElements + (UINT64)InCount * 24 > To.Input + To.InputSize)
    {
        return FALSE;
    }

    for (UINT In = 0; In < InCount; In++)
    {
        const BYTE* Wanted = InElements + In * 24;
        const BYTE* Match = nullptr;
        PCSTR Name;

        if (!HcFxSignatureString(To.Input, To.InputSize, HcReadUint(Wanted), &Name))
            return FALSE;

        for (UINT Out = 0; Out < OutCount && Match == nullptr; Out++)
        {
            const BYTE* Element = OutElements + Out * From.Stride;
            PCSTR OutName;

            if (Link == HC_FX_LINK_GEOMETRY_PIXEL && From.Stride >= 28 && HcReadUint(Element) != From.Stream)
                continue;
            Element += From.Skip;
            if (!HcFxSignatureString(From.Output, From.OutputSize, HcReadUint(Element), &OutName))
                return FALSE;
            if (_stricmp(Name, OutName) == 0 && HcReadUint(Element + 4) == HcReadUint(Wanted + 4))
                Match = Element;
        }

        if (Match != nullptr)
        {
            BYTE InMask = Wanted[20];
            BYTE OutMask = Match[20];

            if (HcReadUint(Match + 16) != HcReadUint(Wanted + 16))
            {
                Diag.Warning(nullptr, 0,
                             "Stage linkage warning: Semantic %s has been placed in different registers in the two stages.",
                             (PCSTR)From.Output + HcReadUint(Match));
                *Compatible = FALSE;
                return TRUE;
            }
            if ((OutMask & InMask) != InMask || HcReadUint(Match + 12) != HcReadUint(Wanted + 12))
            {
                Diag.Warning(nullptr, 0,
                             "Stage linkage warning: Semantic %s has been inconsistently defined in the two stages.",
                             (PCSTR)From.Output + HcReadUint(Match));
                *Compatible = FALSE;
                return TRUE;
            }
            /* Components the consumer reads but the producer never writes */
            if ((InMask & Match[21] & Wanted[21] & OutMask) != 0)
            {
                Diag.Warning(nullptr, 0, "Stage linkage warning: Semantic %s is read from, but it's never written to.",
                             (PCSTR)From.Output + HcReadUint(Match));
                *Compatible = FALSE;
                return TRUE;
            }
            continue;
        }

        /* Values the pipeline makes up itself */
        if (HcFxLinks[Link].From == HcFxStageVertex && _stricmp(Name, "SV_PrimitiveID") == 0)
            continue;
        if (HcFxLinks[Link].To == HcFxStagePixel)
        {
            if (_stricmp(Name, "SV_IsFrontFace") == 0)
                continue;
            if (_stricmp(Name, "SV_SampleIndex") == 0)
            {
                if (!Fx41)
                    continue;
                Diag.Error(nullptr, 0, "ERROR: Semantic %s is not supported in fx_4_1.", Name);
                Failed = TRUE;
                return FALSE;
            }
        }
        *Compatible = FALSE;
        return TRUE;
    }

    return TRUE;
}

/* Pulls the signatures out of a compiled shader; a vertex shader in the geometry slot reads its own outputs */
static BOOL
HcFxReadSignatures(
    _In_ const HC_FX_SHADER& Shader,
    _In_ BOOL GeometrySlot,
    _Out_ HC_FX_SIGNATURES* Out)
{
    HcContainer Container;
    const BYTE* Code;
    UINT CodeSize;

    *Out = HC_FX_SIGNATURES();
    if (FAILED(Container.Open(Shader.Code.data(), Shader.Code.size(), TRUE)))
        return FALSE;

    if (Container.Lookup(HC_TAG_OSGN, &Out->Output, &Out->OutputSize))
    {
        Out->Stride = 24;
        Out->Skip = 0;
    }
    else if (Container.Lookup(HC_TAG_OSG5, &Out->Output, &Out->OutputSize))
    {
        Out->Stride = 28;
        Out->Skip = 4;
    }
    else
    {
        return FALSE;
    }

    if (!Container.Lookup(HC_TAG_ISGN, &Out->Input, &Out->InputSize))
        return FALSE;

    if (GeometrySlot && (Container.Lookup(HC_TAG_SHDR, &Code, &CodeSize) || Container.Lookup(HC_TAG_SHEX, &Code, &CodeSize)))
    {
        UINT Type = CodeSize >= 4 ? HcReadUint(Code) >> 16 : MAXUINT;

        if (Type == D3D10_SB_VERTEX_SHADER)
        {
            Out->Input = Out->Output;
            Out->InputSize = Out->OutputSize;
        }
        else if (Type != D3D10_SB_GEOMETRY_SHADER)
        {
            return FALSE;
        }
    }

    Out->Stream = Shader.Stream;
    return TRUE;
}

BOOL
HcFxBuilder::StagesLink(
    _In_ const std::vector<HC_FX_SIGNATURES>& From,
    _In_ const std::vector<HC_FX_SIGNATURES>& To,
    _In_ UINT Link,
    _Out_ UINT* Linkage)
{
    UINT Good = 0;
    UINT Tried = 0;

    *Linkage = HcFxLinkAll;
    for (const HC_FX_SIGNATURES& Producer : From)
    {
        for (const HC_FX_SIGNATURES& Consumer : To)
        {
            BOOL Compatible;

            if (!SignaturesLink(Producer, Consumer, Link, &Compatible))
                return FALSE;
            Good += Compatible ? 1 : 0;
            Tried++;
            if (Good != 0 && Good < Tried)
            {
                *Linkage = HcFxLinkSome;
                return TRUE;
            }
        }
    }

    if (Good == From.size() * To.size())
        *Linkage = HcFxLinkAll;
    else if (Good == 0)
        *Linkage = HcFxLinkNone;
    else
        return FALSE;
    return TRUE;
}

/* Every shader a stage of the pass may run, null where an element or the assignment has none */
BOOL
HcFxBuilder::StageCandidates(
    _In_ const HC_FX_OUT_ASSIGN& Assign,
    _Out_ std::vector<const HC_FX_SHADER*>& Candidates,
    _Out_ BOOL* Shared)
{
    const HC_FX_VAR* Var = nullptr;

    *Shared = FALSE;
    Candidates.clear();

    if (Assign.Rhs == HC_FX_RHS_INLINE_SHADER || Assign.Rhs == HC_FX_RHS_INLINE_SHADER_5)
    {
        Candidates.push_back(Assign.Shader.Present ? &Assign.Shader : nullptr);
        return TRUE;
    }
    if (Assign.Rhs == HC_FX_RHS_CONSTANT)
    {
        Candidates.push_back(nullptr);
        return TRUE;
    }

    for (const HC_FX_VAR& Object : Objects)
    {
        if (Object.Name == Assign.Name)
            Var = &Object;
    }
    if (Var == nullptr)
    {
        for (const HC_FX_VAR& Object : SharedObjects)
        {
            if (Object.Name == Assign.Name)
                *Shared = TRUE;
        }
        return TRUE;
    }

    {
        UINT Count = Var->Type->Elements != 0 ? Var->Type->Elements : 1;
        BOOL Complete = Var->Initialized == Count;

        if (Assign.Rhs == HC_FX_RHS_VARIABLE)
        {
            Candidates.push_back(Var->Initialized == 1 && !Var->Shaders.empty() && Var->Shaders[0].Present ? &Var->Shaders[0]
                                                                                                         : nullptr);
        }
        else if (Assign.Rhs == HC_FX_RHS_CONSTANT_INDEX)
        {
            Candidates.push_back(Complete && Assign.ConstantIndex < Var->Shaders.size() &&
                                         Var->Shaders[Assign.ConstantIndex].Present
                                     ? &Var->Shaders[Assign.ConstantIndex]
                                     : nullptr);
        }
        else
        {
            for (UINT Index = 0; Index < Count; Index++)
                Candidates.push_back(Complete && Var->Shaders[Index].Present ? &Var->Shaders[Index] : nullptr);
        }
    }
    return TRUE;
}

BOOL
HcFxBuilder::CheckLinkage(
    _In_ const std::string& Technique,
    _In_ const std::string& Pass,
    _In_ const HC_FX_OUT_BLOCK& Assigns)
{
    std::vector<HC_FX_SIGNATURES> Stages[HcFxStageCount];
    UINT Slots[HcFxStageCount] = {};
    UINT Linkage[ARRAYSIZE(HcFxLinks)];
    BOOL Present[HcFxStageCount];
    BOOL Holes[HcFxStageCount];
    PCSTR PassName = Pass.empty() ? "(unnamed)" : Pass.c_str();
    UINT Failing;

    for (const HC_FX_OUT_ASSIGN& Assign : Assigns)
    {
        for (UINT Stage = 0; Stage < HcFxStageCount; Stage++)
        {
            std::vector<const HC_FX_SHADER*> Candidates;
            BOOL Shared;

            if (Assign.State != HcFxStageStates[Stage])
                continue;
            if (!StageCandidates(Assign, Candidates, &Shared))
                return FALSE;
            /* Shaders from an effect pool are not known here */
            if (Shared)
                return TRUE;

            Slots[Stage] += (UINT)Candidates.size();
            for (const HC_FX_SHADER* Shader : Candidates)
            {
                HC_FX_SIGNATURES Signatures;

                if (Shader == nullptr)
                    continue;
                if (!HcFxReadSignatures(*Shader, Stage == HcFxStageGeometry, &Signatures))
                {
                    Failed = TRUE;
                    return FALSE;
                }
                Stages[Stage].push_back(Signatures);
            }
        }
    }

    for (UINT Stage = 0; Stage < HcFxStageCount; Stage++)
    {
        Present[Stage] = Slots[Stage] != 0;
        Holes[Stage] = Stages[Stage].size() < Slots[Stage];
    }

    for (UINT Link = 0; Link < ARRAYSIZE(HcFxLinks); Link++)
    {
        if (!StagesLink(Stages[HcFxLinks[Link].From], Stages[HcFxLinks[Link].To], Link, &Linkage[Link]))
        {
            Failed = TRUE;
            return FALSE;
        }
    }

    /* Null elements in the vertex or pixel slot make a missing link only a possibility */
    for (UINT Link = 0; Link < ARRAYSIZE(HcFxLinks); Link++)
    {
        if (Holes[HcFxStageVertex] && HcFxLinks[Link].From == HcFxStageVertex && Linkage[Link] == HcFxLinkNone)
            Linkage[Link] = HcFxLinkSome;
        if (Holes[HcFxStagePixel] && HcFxLinks[Link].To == HcFxStagePixel && Linkage[Link] == HcFxLinkNone)
            Linkage[Link] = HcFxLinkSome;
    }

    if (Present[HcFxStageHull] != Present[HcFxStageDomain])
    {
        Diag.Error(nullptr, 0,
                   "D3DEffectCompiler: ERROR: If either a HullShader or DomainShader is set then both must be set. "
                   "Technique %s, Pass %s.",
                   Technique.c_str(), PassName);
        Failed = TRUE;
        return FALSE;
    }

    /* A consumer that is always set hides the later links of the same producer */
    for (UINT Link = 0; Link < ARRAYSIZE(HcFxLinks);)
    {
        HC_FX_STAGE To = HcFxLinks[Link].To;
        HC_FX_STAGE From = HcFxLinks[Link].From;

        Link++;
        if (!Present[To] || Holes[To])
            continue;
        while (Link < ARRAYSIZE(HcFxLinks) && HcFxLinks[Link].From == From)
            Linkage[Link++] = HcFxLinkAll;
    }

    for (Failing = 0; Failing < ARRAYSIZE(HcFxLinks); Failing++)
    {
        if (Linkage[Failing] == HcFxLinkNone)
            break;
        if (Linkage[Failing] == HcFxLinkSome)
        {
            Diag.Warning(nullptr, 0,
                         "D3DEffectCompiler: WARNING: There exist invalid %s-%s combinations in Technique %s, Pass %s, "
                         "depending on which elements of the specified shader array(s) are chosen.",
                         HcFxStageNames[HcFxLinks[Failing].From], HcFxStageNames[HcFxLinks[Failing].To],
                         Technique.c_str(), PassName);
        }
    }
    if (Failing == ARRAYSIZE(HcFxLinks))
        return TRUE;

    Diag.Error(nullptr, 0, "D3DEffectCompiler: ERROR: No valid %s-%s combination could be found in Technique %s, Pass %s.",
               HcFxStageNames[HcFxLinks[Failing].From], HcFxStageNames[HcFxLinks[Failing].To], Technique.c_str(),
               PassName);

    /* The failing link is checked again so its stage warnings show up after the error */
    {
        UINT Ignored;

        StagesLink(Stages[HcFxLinks[Failing].From], Stages[HcFxLinks[Failing].To], Failing, &Ignored);
    }
    Failed = TRUE;
    return FALSE;
}
