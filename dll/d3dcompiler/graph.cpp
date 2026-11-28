/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ID3D11FunctionLinkingGraph and ID3D11LinkingNode objects and D3DCreateFunctionLinkingGraph
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"
#include "module.hpp"
#include "diag.hpp"

/* Largest signature either end of the graph can have */
#define HC_GRAPH_MAX_SIGNATURE 128

/* Message numbers, shown as X<number> in the error text */
#define HC_GRAPH_E_ARGUMENT 9000
#define HC_GRAPH_E_INPUT_SET 9001
#define HC_GRAPH_E_OUTPUT_SET 9002
#define HC_GRAPH_E_INPUT_FIRST 9003
#define HC_GRAPH_E_OUTPUT_LAST 9004
#define HC_GRAPH_E_OUTPUT_COUNT 9006
#define HC_GRAPH_E_FUNCTION 9007
#define HC_GRAPH_E_SOURCE_INDEX 9008
#define HC_GRAPH_E_DESTINATION_INDEX 9009
#define HC_GRAPH_E_NODE_ORDER 9010
#define HC_GRAPH_E_PARAMETER 9011
#define HC_GRAPH_E_MISMATCH 9012
#define HC_GRAPH_E_VOID 9013
#define HC_GRAPH_W_UNINITIALIZED 9015
#define HC_GRAPH_E_DUPLICATE 9018
#define HC_GRAPH_E_PROTOTYPE 9020
#define HC_GRAPH_E_NO_NODES 9021
#define HC_GRAPH_E_INSTANTIATED 9022
#define HC_GRAPH_E_SEMANTIC 9023
#define HC_GRAPH_E_NAME 9024
#define HC_GRAPH_E_REGISTER 9025
#define HC_GRAPH_E_INITIALIZED 9027
#define HC_GRAPH_E_SWIZZLE 9028
#define HC_GRAPH_W_OUTPUT_UNINITIALIZED 9301
#define HC_GRAPH_W_PRECISION 9302

#define HC_NO_COMPONENT 0xFF

/* Every message names the method it came from */
#define HC_FLG "ID3D11FunctionLinkingGraph::"

static const char HcComponentNames[] = "xyzw";

/* Holds the graph lock for the scope it lives in */
class HcScopedLock
{
public:
    HcScopedLock(
        _Inout_ CRITICAL_SECTION* Section)
        : Held(Section)
    {
        EnterCriticalSection(Held);
    }

    ~HcScopedLock(VOID)
    {
        LeaveCriticalSection(Held);
    }

private:
    CRITICAL_SECTION* Held;
};

static BOOL
HcIsIdentifierChar(
    _In_ char Char)
{
    return (Char >= 'a' && Char <= 'z') || (Char >= 'A' && Char <= 'Z') || (Char >= '0' && Char <= '9') || Char == '_';
}

/* Names and semantics are letters, digits and underscores, a leading digit included */
static BOOL
HcIsIdentifier(
    _In_opt_z_ LPCSTR Text)
{
    if (Text == nullptr || !HcIsIdentifierChar(*Text))
        return FALSE;

    for (LPCSTR Scan = Text + 1; *Scan != '\0'; Scan++)
    {
        if (!HcIsIdentifierChar(*Scan))
            return FALSE;
    }

    return TRUE;
}

static BYTE
HcComponentOf(
    _In_ char Char)
{
    switch (Char)
    {
        case 'x':
        case 'r':
            return 0;
        case 'y':
        case 'g':
            return 1;
        case 'z':
        case 'b':
            return 2;
        case 'w':
        case 'a':
            return 3;
        default:
            return HC_NO_COMPONENT;
    }
}

/* Up to four known letters, all from xyzw or all from rgba; anything past four is ignored */
static BOOL
HcIsSwizzle(
    _In_z_ LPCSTR Swizzle)
{
    BOOL Positional = FALSE;
    BYTE Component;

    for (UINT Index = 0; Index < 4 && Swizzle[Index] != '\0'; Index++)
    {
        Component = HcComponentOf(Swizzle[Index]);
        if (Component == HC_NO_COMPONENT)
            return FALSE;

        if (Index == 0)
            Positional = Swizzle[Index] == HcComponentNames[Component];
        else if (Positional != (Swizzle[Index] == HcComponentNames[Component]))
            return FALSE;
    }

    return TRUE;
}

static BOOL
HcIsSignatureType(
    _In_ D3D_SHADER_VARIABLE_TYPE Type)
{
    switch (Type)
    {
        case D3D_SVT_BOOL:
        case D3D_SVT_INT:
        case D3D_SVT_FLOAT:
        case D3D_SVT_UINT:
        case D3D_SVT_UINT8:
        case D3D_SVT_MIN10FLOAT:
        case D3D_SVT_MIN16FLOAT:
        case D3D_SVT_MIN12INT:
        case D3D_SVT_MIN16INT:
        case D3D_SVT_MIN16UINT:
            return TRUE;
        default:
            return FALSE;
    }
}

/* Minimum precision types pass to and from the full precision type they stand for */
static D3D_SHADER_VARIABLE_TYPE
HcBaseType(
    _In_ D3D_SHADER_VARIABLE_TYPE Type)
{
    switch (Type)
    {
        case D3D_SVT_MIN8FLOAT:
        case D3D_SVT_MIN10FLOAT:
        case D3D_SVT_MIN16FLOAT:
            return D3D_SVT_FLOAT;
        case D3D_SVT_MIN12INT:
        case D3D_SVT_MIN16INT:
            return D3D_SVT_INT;
        case D3D_SVT_MIN16UINT:
            return D3D_SVT_UINT;
        default:
            return Type;
    }
}

/* TRUE when Narrow keeps less precision than Wide */
static BOOL
HcLosesPrecision(
    _In_ D3D_SHADER_VARIABLE_TYPE Narrow,
    _In_ D3D_SHADER_VARIABLE_TYPE Wide)
{
    switch (Narrow)
    {
        case D3D_SVT_MIN8FLOAT:
            return Wide == D3D_SVT_FLOAT || Wide == D3D_SVT_MIN10FLOAT || Wide == D3D_SVT_MIN16FLOAT;
        case D3D_SVT_MIN10FLOAT:
            return Wide == D3D_SVT_FLOAT || Wide == D3D_SVT_MIN16FLOAT;
        case D3D_SVT_MIN16FLOAT:
            return Wide == D3D_SVT_FLOAT;
        case D3D_SVT_MIN12INT:
            return Wide == D3D_SVT_INT || Wide == D3D_SVT_MIN16INT;
        case D3D_SVT_MIN16INT:
            return Wide == D3D_SVT_INT;
        case D3D_SVT_MIN16UINT:
            return Wide == D3D_SVT_UINT;
        default:
            return FALSE;
    }
}

static BOOL
HcIsMatrix(
    _In_ D3D_SHADER_VARIABLE_CLASS Class)
{
    return Class == D3D_SVC_MATRIX_ROWS || Class == D3D_SVC_MATRIX_COLUMNS;
}

/* Two optional strings match when both are missing or both hold the same text */
static BOOL
HcSameText(
    _In_ BOOL HasFirst,
    _In_ const std::string& First,
    _In_ BOOL HasSecond,
    _In_ const std::string& Second)
{
    if (!HasFirst || !HasSecond)
        return HasFirst == HasSecond;

    return First == Second;
}

/* TRUE when two parameters of the node share a name or a semantic */
static BOOL
HcHasDuplicates(
    _In_ const HcGraphNode* Node)
{
    const std::vector<HC_GRAPH_PARAMETER>& List = Node->Parameters;

    for (SIZE_T First = 0; First < List.size(); First++)
    {
        for (SIZE_T Second = First + 1; Second < List.size(); Second++)
        {
            if (List[First].HasName && List[Second].HasName && List[First].Name == List[Second].Name)
                return TRUE;
            if (List[First].HasSemantic && List[Second].HasSemantic && List[First].Semantic == List[Second].Semantic)
                return TRUE;
        }
    }

    return FALSE;
}

/* TRUE when a parameter name shows up in both signatures */
static BOOL
HcSharesNames(
    _In_ const HcGraphNode* Input,
    _In_ const HcGraphNode* Output)
{
    for (SIZE_T First = 1; First < Input->Parameters.size(); First++)
    {
        for (SIZE_T Second = 1; Second < Output->Parameters.size(); Second++)
        {
            const HC_GRAPH_PARAMETER& Left = Input->Parameters[First];
            const HC_GRAPH_PARAMETER& Right = Output->Parameters[Second];

            if (Left.HasName && Right.HasName && Left.Name == Right.Name)
                return TRUE;
        }
    }

    return FALSE;
}

HcGraphNode::HcGraphNode(
    _In_ HC_NODE_KIND NodeKind,
    _In_ UINT NodeIndex)
    : Kind(NodeKind),
      Index(NodeIndex)
{
}

HcGraphNode::~HcGraphNode(VOID)
{
    if (Module != nullptr)
        Module->Release();
}

STDMETHODIMP
HcGraphNode::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D11LinkingNode))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D11LinkingNode*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcGraphNode::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcGraphNode::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

HcCallGraph::HcCallGraph(VOID)
{
    InitializeCriticalSection(&Lock);
}

HcCallGraph::~HcCallGraph(VOID)
{
    if (ImplicitInput != nullptr)
        ImplicitInput->Release();
    if (ImplicitOutput != nullptr)
        ImplicitOutput->Release();

    for (HcGraphNode* Node : Nodes)
        Node->Release();

    DeleteCriticalSection(&Lock);
}

HRESULT
HcCallGraph::Error(
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    Messages += HcFormat("error X%u: ", Number) + HcFormatV(Format, Arguments) + "\n";
    va_end(Arguments);

    Failed = TRUE;
    return E_FAIL;
}

VOID
HcCallGraph::Warning(
    _In_ UINT Number,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    Messages += HcFormat("warning X%u: ", Number) + HcFormatV(Format, Arguments) + "\n";
    va_end(Arguments);
}

STDMETHODIMP
HcCallGraph::QueryInterface(
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    if (Object == nullptr)
        return E_FAIL;

    if (!IsEqualGUID(Riid, IID_ID3D11FunctionLinkingGraph))
    {
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    *Object = static_cast<ID3D11FunctionLinkingGraph*>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
HcCallGraph::AddRef(VOID)
{
    return InterlockedIncrement(&RefCount);
}

STDMETHODIMP_(ULONG)
HcCallGraph::Release(VOID)
{
    ULONG Remaining = InterlockedDecrement(&RefCount);

    if (Remaining == 0)
        delete this;

    return Remaining;
}

HRESULT
HcCallGraph::AddSignature(
    _In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters,
    _In_ UINT Count,
    _In_ BOOL Input,
    _Outptr_ ID3D11LinkingNode** Node)
{
    HC_GRAPH_PARAMETER* Parameter;
    HcGraphNode* Created;
    HRESULT hr = S_OK;

    if (Failed)
        return E_FAIL;

    *Node = nullptr;
    Created = new (std::nothrow) HcGraphNode(Input ? HcNodeInput : HcNodeOutput, (UINT)Nodes.size());
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Created->Function = Input ? "Input" : "Output";
    Created->Parameters.resize(Count + 1);
    Created->Parameters[0].Node = Created;

    for (UINT Index = 0; Index < Count; Index++)
    {
        const D3D11_PARAMETER_DESC* Desc = &Parameters[Index];

        Parameter = &Created->Parameters[Index + 1];
        Parameter->Node = Created;
        Parameter->Index = Index + 1;

        /* Unnamed parameters get a name built from the node and their position */
        if (Desc->Name != nullptr)
        {
            if (!HcIsIdentifier(Desc->Name))
            {
                hr = Error(HC_GRAPH_E_NAME, HC_FLG "SetSignature: illegal name for parameter %u", Index);
                break;
            }

            Parameter->Name = Desc->Name;
        }
        else
        {
            Parameter->Name = HcFormat("__%s_n%u_%u", Created->Function.c_str(), Created->Index, Index);
        }

        Parameter->HasName = TRUE;
        if (!HcIsIdentifier(Desc->SemanticName))
        {
            hr = Error(HC_GRAPH_E_SEMANTIC, HC_FLG "SetSignature: illegal semantic name for parameter %u", Index);
            break;
        }

        Parameter->HasSemantic = TRUE;
        Parameter->Semantic = Desc->SemanticName;
        Parameter->Class = Desc->Class;
        if (Desc->Class != D3D_SVC_SCALAR && Desc->Class != D3D_SVC_VECTOR && !HcIsMatrix(Desc->Class))
        {
            hr = Error(HC_GRAPH_E_PARAMETER, HC_FLG "SetSignature: unknown class for parameter %u", Index);
            break;
        }

        Parameter->Rows = Desc->Class == D3D_SVC_MATRIX_COLUMNS ? Desc->Columns : Desc->Rows;
        Parameter->Columns = Desc->Class == D3D_SVC_MATRIX_COLUMNS ? Desc->Rows : Desc->Columns;
        if (Parameter->Rows - 1 > 3)
        {
            hr = Error(HC_GRAPH_E_PARAMETER, HC_FLG "SetSignature: NumRows must be between 1 and 4 for parameter %u", Index);
            break;
        }

        if (Parameter->Columns - 1 > 3)
        {
            hr = Error(HC_GRAPH_E_PARAMETER, HC_FLG "SetSignature: NumColums must be between 1 and 4 for parameter %u",
                       Index);
            break;
        }

        Parameter->Type = Desc->Type;
        if (!HcIsSignatureType(Desc->Type))
        {
            hr = Error(HC_GRAPH_E_PARAMETER, HC_FLG "SetSignature: illegal type for parameter %u", Index);
            break;
        }

        Parameter->Interpolation = Desc->InterpolationMode;
        if ((UINT)Desc->InterpolationMode > D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE)
        {
            hr = Error(HC_GRAPH_E_PARAMETER, HC_FLG "SetSignature: unknown interpolation mode for parameter %u", Index);
            break;
        }

        /* Input values flow out of the input signature and into the output one */
        Parameter->Flags = Input ? D3D_PF_OUT : D3D_PF_IN;
        Parameter->FirstInRegister = MAXUINT;
        Parameter->FirstInComponent = MAXUINT;
        Parameter->FirstOutRegister = MAXUINT;
        Parameter->FirstOutComponent = MAXUINT;
    }

    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    Nodes.push_back(Created);
    Created->AddRef();
    *Node = Created;
    return S_OK;
}

STDMETHODIMP
HcCallGraph::SetInputSignature(
    _In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters,
    _In_ UINT Count,
    _COM_Outptr_ ID3D11LinkingNode** Node)
{
    HcScopedLock Guard(&Lock);
    HRESULT hr;

    if (Failed)
        return E_FAIL;
    if ((Parameters == nullptr && Count != 0) || Node == nullptr)
        return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "SetInputSignature: NULL parameter");
    if (Count > HC_GRAPH_MAX_SIGNATURE)
    {
        return Error(HC_GRAPH_E_ARGUMENT,
                     HC_FLG "SetInputSignature: too many parameters (%u) in the input signature (max=%u)",
                     Count, HC_GRAPH_MAX_SIGNATURE);
    }

    if (!Nodes.empty())
    {
        if (Nodes.back()->Kind == HcNodeInput)
            return Error(HC_GRAPH_E_INPUT_SET, HC_FLG "SetInputSignature: input signature has already been set");

        return Error(HC_GRAPH_E_INPUT_FIRST, HC_FLG "SetInputSignature: input signature must be the first FLG node");
    }

    hr = AddSignature(Parameters, Count, TRUE, Node);
    if (SUCCEEDED(hr) && HcHasDuplicates(Nodes.front()))
    {
        hr = Error(HC_GRAPH_E_DUPLICATE,
                   HC_FLG "SetInputSignature: input signature has duplicate parameter names/semantics");
    }

    return hr;
}

STDMETHODIMP
HcCallGraph::SetOutputSignature(
    _In_reads_opt_(Count) const D3D11_PARAMETER_DESC* Parameters,
    _In_ UINT Count,
    _COM_Outptr_ ID3D11LinkingNode** Node)
{
    HcScopedLock Guard(&Lock);
    HRESULT hr;

    if (Failed)
        return E_FAIL;

    if ((Parameters == nullptr && Count != 0) || Node == nullptr)
    {
        Error(HC_GRAPH_E_ARGUMENT, HC_FLG "SetOutputSignature: NULL parameter");
        return E_INVALIDARG;
    }

    if (Count > HC_GRAPH_MAX_SIGNATURE)
    {
        Error(HC_GRAPH_E_OUTPUT_COUNT,
              HC_FLG "SetOutputSignature: too many parameters (%u) in the output signature (max=%u)", Count,
              HC_GRAPH_MAX_SIGNATURE);
        return E_INVALIDARG;
    }

    if (Nodes.empty())
        return Error(HC_GRAPH_E_OUTPUT_LAST, HC_FLG "SetOutputSignature: output signature must be the last FLG node");
    if (Nodes.back()->Kind == HcNodeOutput)
    {
        return Error(HC_GRAPH_E_OUTPUT_SET,
                     HC_FLG "SetOutputSignature: output signature has already been specified");
    }

    hr = AddSignature(Parameters, Count, FALSE, Node);
    if (FAILED(hr))
        return hr;

    if (HcHasDuplicates(Nodes.back()))
    {
        return Error(HC_GRAPH_E_DUPLICATE,
                     HC_FLG "SetOutputSignature: output signature has duplicate parameter names/semantics");
    }

    if (HcSharesNames(Nodes.front(), Nodes.back()))
    {
        return Error(HC_GRAPH_E_DUPLICATE,
                     HC_FLG "SetOutputSignature: input and output signatures have duplicate parameter names");
    }

    return S_OK;
}

STDMETHODIMP
HcCallGraph::CallFunction(
    _In_opt_ LPCSTR Namespace,
    _In_ ID3D11Module* Module,
    _In_ LPCSTR Name,
    _COM_Outptr_ ID3D11LinkingNode** Node)
{
    HcScopedLock Guard(&Lock);
    HcLibraryFunction* Prototype;
    ID3D11LinkingNode* Signature;
    HC_GRAPH_PARAMETER* Parameter;
    HcGraphNode* Created;
    HcLoadedModule* Owner;
    HRESULT hr = S_OK;

    if (Failed || Instantiated)
        return E_FAIL;

    if (Module == nullptr || Name == nullptr || Node == nullptr)
    {
        Error(HC_GRAPH_E_ARGUMENT, HC_FLG "CallFunction: NULL parameter");
        return E_INVALIDARG;
    }

    /* Calling first sets an empty input signature, which the graph keeps a reference to */
    if (Nodes.empty())
    {
        hr = SetInputSignature(nullptr, 0, &Signature);
        if (FAILED(hr))
            return hr;

        ImplicitInput = static_cast<HcGraphNode*>(Signature);
    }

    if (Nodes.back()->Kind == HcNodeOutput)
    {
        return Error(HC_GRAPH_E_OUTPUT_LAST,
                     HC_FLG "CallFunction: a function cannot be called after the output signature has been set");
    }

    if (*Name == '\0')
        return Error(HC_GRAPH_E_FUNCTION, HC_FLG "CallFunction: function name cannot be empty");

    *Node = nullptr;
    Owner = static_cast<HcLoadedModule*>(Module);
    Prototype = Owner->Library != nullptr ? Owner->Library->FindFunction(Name) : nullptr;
    if (Prototype == nullptr)
        return Error(HC_GRAPH_E_FUNCTION, HC_FLG "CallFunction: function '%s' prototype is not found in the module", Name);

    Created = new (std::nothrow) HcGraphNode(HcNodeCall, (UINT)Nodes.size());
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Created->Function = Name;
    Created->Namespace = Namespace != nullptr ? Namespace : "";
    Created->Module = Owner;
    Created->Module->AddRef();
    Created->Prototype = Prototype;
    Created->Parameters.resize(Prototype->Parameters.size());

    for (UINT Index = 0; Index < Created->Parameters.size(); Index++)
    {
        const D3D12_PARAMETER_DESC* Desc = &Prototype->Parameters[Index].Desc;

        Parameter = &Created->Parameters[Index];
        Parameter->Node = Created;
        Parameter->Index = Index;
        Parameter->HasName = Desc->Name != nullptr;
        if (Parameter->HasName)
            Parameter->Name = Desc->Name;

        Parameter->HasSemantic = Desc->SemanticName != nullptr;
        if (Parameter->HasSemantic)
            Parameter->Semantic = Desc->SemanticName;

        Parameter->Class = Desc->Class;
        Parameter->Type = Desc->Type;
        Parameter->Rows = Desc->Class == D3D_SVC_MATRIX_COLUMNS ? Desc->Columns : Desc->Rows;
        Parameter->Columns = Desc->Class == D3D_SVC_MATRIX_COLUMNS ? Desc->Rows : Desc->Columns;
        Parameter->Interpolation = Desc->InterpolationMode;
        Parameter->Flags = Desc->Flags;
        Parameter->FirstInRegister = Desc->FirstInRegister;
        Parameter->FirstInComponent = Desc->FirstInComponent;
        Parameter->FirstOutRegister = Desc->FirstOutRegister;
        Parameter->FirstOutComponent = Desc->FirstOutComponent;

        /* Values have to start at the first component of their registers */
        if ((Parameter->Flags & D3D_PF_IN) && (Parameter->FirstInComponent != 0 || Parameter->Rows - 1 > 3))
        {
            hr = Error(HC_GRAPH_E_REGISTER,
                       HC_FLG "CallFunction: function '%s' input parameter %u has unsupported register mapping", Name, Index);
            break;
        }

        if ((Parameter->Flags & D3D_PF_OUT) && (Parameter->FirstOutComponent != 0 || Parameter->Columns - 1 > 3))
        {
            hr = Error(HC_GRAPH_E_REGISTER,
                       HC_FLG "CallFunction: function '%s' output parameter %u has unsupported register mapping", Name, Index);
            break;
        }
    }

    /* Every call of the same namespace and function has to agree on the prototype */
    for (SIZE_T Other = 1; SUCCEEDED(hr) && Other < Nodes.size(); Other++)
    {
        const HcGraphNode* Earlier = Nodes[Other];

        if (Earlier->Function != Created->Function || Earlier->Namespace != Created->Namespace)
            continue;

        if (Earlier->Parameters.size() != Created->Parameters.size())
        {
            hr = Error(HC_GRAPH_E_PROTOTYPE,
                       HC_FLG "CallFunction: %s::%s function has non-matching prototypes (different parameter counts)",
                       Created->Namespace.c_str(), Name);
            break;
        }

        for (UINT Index = 0; Index < Created->Parameters.size(); Index++)
        {
            const HC_GRAPH_PARAMETER& Mine = Created->Parameters[Index];
            const HC_GRAPH_PARAMETER& Theirs = Earlier->Parameters[Index];

            if (Mine.Type != Theirs.Type || Mine.Class != Theirs.Class || Mine.Rows != Theirs.Rows ||
                Mine.Columns != Theirs.Columns || Mine.Interpolation != Theirs.Interpolation ||
                !HcSameText(Mine.HasName, Mine.Name, Theirs.HasName, Theirs.Name) ||
                !HcSameText(Mine.HasSemantic, Mine.Semantic, Theirs.HasSemantic, Theirs.Semantic))
            {
                hr = Error(HC_GRAPH_E_PROTOTYPE,
                           HC_FLG "CallFunction: %s::%s function has non-matching prototypes (parameter %u)",
                           Created->Namespace.c_str(), Name, Index);
                break;
            }
        }
    }

    if (FAILED(hr))
    {
        Created->Release();
        return hr;
    }

    Nodes.push_back(Created);
    Created->AddRef();
    *Node = Created;
    return S_OK;
}

STDMETHODIMP
HcCallGraph::PassValue(
    _In_ ID3D11LinkingNode* Source,
    _In_ INT SourceParameter,
    _In_ ID3D11LinkingNode* Destination,
    _In_ INT DestinationParameter)
{
    return PassValueWithSwizzle(Source, SourceParameter, nullptr, Destination, DestinationParameter, nullptr);
}

HRESULT
HcCallGraph::ReadSourceComponents(
    _In_ const HC_GRAPH_PARAMETER* From,
    _In_opt_z_ LPCSTR Swizzle,
    _Out_writes_(4) BYTE* Components,
    _Out_ UINT* Count)
{
    UINT Index;

    memset(Components, HC_NO_COMPONENT, 4);
    *Count = 0;
    if (From->Columns - 1 > 3)
        return E_FAIL;

    /* Without a swizzle a scalar is replicated and a vector is passed whole */
    if (Swizzle == nullptr)
    {
        if (From->Columns == 1)
        {
            memset(Components, 0, 4);
            *Count = 4;
            return S_OK;
        }

        for (Index = 0; Index < From->Columns; Index++)
            Components[Index] = (BYTE)Index;

        *Count = From->Columns;
        return S_OK;
    }

    for (Index = 0; Index < 4 && Swizzle[Index] != '\0'; Index++)
    {
        Components[Index] = HcComponentOf(Swizzle[Index]);
        if (Components[Index] == HC_NO_COMPONENT)
        {
            return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: illegal character in the swizzle string '%s'",
                         Swizzle);
        }

        if (Components[Index] >= From->Columns)
        {
            return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: %s parameter component '%c' is not defined",
                         "source", Swizzle[Index]);
        }
    }

    if (Index == 0)
        return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: swizzle string cannot be empty");

    *Count = Index;
    return S_OK;
}

HRESULT
HcCallGraph::ReadDestinationComponents(
    _In_ const HC_GRAPH_PARAMETER* To,
    _In_opt_z_ LPCSTR Swizzle,
    _Out_writes_(4) BYTE* Components,
    _Out_ UINT* Count)
{
    UINT Index;

    memset(Components, HC_NO_COMPONENT, 4);
    *Count = 0;
    if (To->Columns - 1 > 3)
        return E_FAIL;

    if (Swizzle == nullptr)
    {
        for (Index = 0; Index < To->Columns; Index++)
            Components[Index] = (BYTE)Index;

        *Count = To->Columns;
        return S_OK;
    }

    for (Index = 0; Index < 4 && Swizzle[Index] != '\0'; Index++)
    {
        Components[Index] = HcComponentOf(Swizzle[Index]);
        if (Components[Index] == HC_NO_COMPONENT)
        {
            return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: illegal character in the swizzle string '%s'",
                         Swizzle);
        }

        if (Components[Index] >= To->Columns)
        {
            return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: %s parameter component '%c' is not defined",
                         "destination", Swizzle[Index]);
        }
    }

    if (Index == 0)
        return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: swizzle string cannot be empty");

    *Count = Index;
    return S_OK;
}

STDMETHODIMP
HcCallGraph::PassValueWithSwizzle(
    _In_ ID3D11LinkingNode* Source,
    _In_ INT SourceParameter,
    _In_opt_ LPCSTR SourceSwizzle,
    _In_ ID3D11LinkingNode* Destination,
    _In_ INT DestinationParameter,
    _In_opt_ LPCSTR DestinationSwizzle)
{
    HcScopedLock Guard(&Lock);
    BYTE SourceComponents[8];
    BYTE DestinationComponents[8];
    HC_GRAPH_PARAMETER* From;
    HC_GRAPH_PARAMETER* To;
    HC_GRAPH_EDGE* Edge = nullptr;
    HcGraphNode* SourceNode;
    HcGraphNode* DestinationNode;
    UINT SourceCount;
    UINT Count;
    HRESULT hr;

    if (Failed || Instantiated)
        return E_FAIL;

    if (Source == nullptr || Destination == nullptr)
    {
        Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: NULL parameter");
        return E_INVALIDARG;
    }

    SourceNode = static_cast<HcGraphNode*>(Source);
    DestinationNode = static_cast<HcGraphNode*>(Destination);
    if (SourceNode->Index >= DestinationNode->Index)
    {
        return Error(HC_GRAPH_E_NODE_ORDER,
                     HC_FLG "PassValueWithSwizzle: source node must preceed destination node in FLG");
    }

    if (SourceSwizzle != nullptr && !HcIsSwizzle(SourceSwizzle))
        return Error(HC_GRAPH_E_SWIZZLE, HC_FLG "PassValueWithSwizzle: bad source swizzle '%s'", SourceSwizzle);
    if (DestinationSwizzle != nullptr && !HcIsSwizzle(DestinationSwizzle))
        return Error(HC_GRAPH_E_SWIZZLE, HC_FLG "PassValueWithSwizzle: bad destination swizzle '%s'", DestinationSwizzle);

    /* Callers count parameters from 0 and name the return value of a call -1 */
    if (SourceParameter >= 0)
        SourceParameter = (INT)((UINT)SourceParameter + 1);
    else if (SourceParameter == -1 && SourceNode->Kind == HcNodeCall)
        SourceParameter = 0;

    if (DestinationParameter >= 0)
        DestinationParameter = (INT)((UINT)DestinationParameter + 1);
    else if (DestinationParameter == -1 && DestinationNode->Kind == HcNodeCall)
        DestinationParameter = 0;

    if (SourceParameter < 0 || SourceParameter >= (INT)SourceNode->Parameters.size())
        return Error(HC_GRAPH_E_SOURCE_INDEX, HC_FLG "PassValueWithSwizzle: illegal source parameter index");
    if (DestinationParameter <= 0 || DestinationParameter >= (INT)DestinationNode->Parameters.size())
        return Error(HC_GRAPH_E_DESTINATION_INDEX, HC_FLG "PassValueWithSwizzle: illegal destination parameter index");

    From = &SourceNode->Parameters[SourceParameter];
    To = &DestinationNode->Parameters[DestinationParameter];
    if (SourceNode->Kind == HcNodeCall && !(From->Flags & D3D_PF_OUT))
    {
        return Error(HC_GRAPH_E_MISMATCH,
                     HC_FLG "PassValueWithSwizzle: source parameter must be an INOUT or OUT parameter");
    }

    if (DestinationNode->Kind == HcNodeCall && !(To->Flags & D3D_PF_IN))
    {
        return Error(HC_GRAPH_E_MISMATCH,
                     HC_FLG "PassValueWithSwizzle: destination parameter must be an INOUT or IN parameter");
    }

    if (!(From->Flags & D3D_PF_OUT))
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: value must be produced by an output parameter");
    if (!(To->Flags & D3D_PF_IN))
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: value must be consumed by an input parameter");
    if (From->Type == D3D_SVT_VOID || To->Type == D3D_SVT_VOID)
        return Error(HC_GRAPH_E_VOID, HC_FLG "PassValueWithSwizzle: cannot pass values for parameters of type void");
    if (HcBaseType(From->Type) != HcBaseType(To->Type))
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: incompatible element types");

    if (From->Type != To->Type && HcLosesPrecision(To->Type, From->Type))
    {
        Warning(HC_GRAPH_W_PRECISION,
                HC_FLG "PassValueWithSwizzle: possible loss of precision when passing value from <%u, %d> to <%u, %d> "
                "(<NodeId, ParamId>)",
                SourceNode->Index, SourceParameter - 1, DestinationNode->Index, DestinationParameter - 1);
    }

    if (From->Rows != To->Rows)
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: incompatible row dimensions");

    /* Scalars and vectors mix freely, matrices only pass to the same kind of matrix */
    if (From->Class != To->Class && (From->Class > D3D_SVC_VECTOR || To->Class > D3D_SVC_VECTOR))
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: incompatible type classes");

    if (HcIsMatrix(To->Class))
    {
        if (From->Columns != To->Columns)
            return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: incompatible column dimensions");
        if (SourceSwizzle != nullptr || DestinationSwizzle != nullptr)
            return Error(HC_GRAPH_E_ARGUMENT, HC_FLG "PassValueWithSwizzle: swizzle is not supported for matrices");
    }

    hr = ReadSourceComponents(From, SourceSwizzle, SourceComponents, &SourceCount);
    if (FAILED(hr))
        return hr;

    hr = ReadDestinationComponents(To, DestinationSwizzle, DestinationComponents, &Count);
    if (FAILED(hr))
        return hr;

    if (SourceCount < Count)
        return Error(HC_GRAPH_E_MISMATCH, HC_FLG "PassValueWithSwizzle: source value has too few components");

    /* Extra source components are dropped, each destination component is written once */
    memset(SourceComponents + Count, HC_NO_COMPONENT, sizeof(SourceComponents) - Count);
    memset(DestinationComponents + Count, HC_NO_COMPONENT, sizeof(DestinationComponents) - Count);
    for (UINT Index = 0; Index < Count; Index++)
    {
        if (To->Written[DestinationComponents[Index]])
        {
            return Error(HC_GRAPH_E_INITIALIZED,
                         HC_FLG "PassValueWithSwizzle: destination parameter component '%c' has already been initialized",
                         HcComponentNames[DestinationComponents[Index]]);
        }

        To->Written[DestinationComponents[Index]] = TRUE;
    }

    /* A second pass between the same two parameters extends the first one */
    for (HC_GRAPH_EDGE* Candidate : From->Outgoing)
    {
        if (Candidate->Destination != To)
            continue;
        if (Candidate->Count + Count > 4)
            return E_FAIL;

        memcpy(SourceComponents + Count, Candidate->SourceComponents, Candidate->Count);
        memcpy(DestinationComponents + Count, Candidate->DestinationComponents, Candidate->Count);
        Count += Candidate->Count;
        Edge = Candidate;
        break;
    }

    /* Keep the pairs ordered by destination component */
    for (UINT Index = 0; Index < Count; Index++)
    {
        UINT Lowest = Index;

        for (UINT Scan = Index + 1; Scan < Count; Scan++)
        {
            if (DestinationComponents[Scan] < DestinationComponents[Lowest])
                Lowest = Scan;
        }

        std::swap(DestinationComponents[Index], DestinationComponents[Lowest]);
        std::swap(SourceComponents[Index], SourceComponents[Lowest]);
    }

    if (Edge == nullptr)
    {
        std::unique_ptr<HC_GRAPH_EDGE> Created(new (std::nothrow) HC_GRAPH_EDGE());

        if (!Created)
            return E_OUTOFMEMORY;

        Edge = Created.get();
        Edge->Source = From;
        Edge->Destination = To;
        Edges.push_back(std::move(Created));
        From->Outgoing.push_back(Edge);
        To->Incoming.push_back(Edge);
    }

    Edge->Count = Count;
    memcpy(Edge->SourceComponents, SourceComponents, sizeof(Edge->SourceComponents));
    memcpy(Edge->DestinationComponents, DestinationComponents, sizeof(Edge->DestinationComponents));
    return S_OK;
}

STDMETHODIMP
HcCallGraph::GetLastError(
    _Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors)
{
    HcScopedLock Guard(&Lock);

    if (Errors == nullptr)
        return S_FALSE;

    if (Messages.empty())
    {
        *Errors = nullptr;
        return S_OK;
    }

    return HcCreateBlobFrom(Messages.c_str(), Messages.size() + 1, Errors);
}

STDMETHODIMP
HcCallGraph::CreateModuleInstance(
    _COM_Outptr_ ID3D11ModuleInstance** Instance,
    _Always_(_Outptr_opt_result_maybenull_) ID3DBlob** Errors)
{
    HcScopedLock Guard(&Lock);
    ID3D11LinkingNode* Signature;
    HcBoundModule* Created;
    HRESULT hr;

    if (Failed)
    {
        hr = E_FAIL;
    }
    else if (Instantiated)
    {
        hr = Error(HC_GRAPH_E_INSTANTIATED, HC_FLG "CreateModuleInstance: FLG module instance has already been created");
    }
    else if (Instance == nullptr)
    {
        Error(HC_GRAPH_E_ARGUMENT, HC_FLG "CreateModuleInstance: NULL parameter");
        hr = E_INVALIDARG;
    }
    else if (Nodes.empty())
    {
        hr = Error(HC_GRAPH_E_NO_NODES, HC_FLG "CreateModuleInstance: FLG has no nodes");
    }
    else
    {
        /* A graph without an output signature gets an empty one */
        hr = S_OK;
        if (Nodes.back()->Kind != HcNodeOutput)
        {
            hr = SetOutputSignature(nullptr, 0, &Signature);
            if (SUCCEEDED(hr))
                ImplicitOutput = static_cast<HcGraphNode*>(Signature);
        }
    }

    if (FAILED(hr))
    {
        if (Errors != nullptr)
            GetLastError(Errors);

        return hr;
    }

    /* Inputs that nothing writes are allowed, but every missing component is reported */
    for (SIZE_T Index = 1; Index < Nodes.size(); Index++)
    {
        const HcGraphNode* Node = Nodes[Index];

        for (const HC_GRAPH_PARAMETER& Parameter : Node->Parameters)
        {
            if (!(Parameter.Flags & D3D_PF_IN))
                continue;

            for (UINT Component = 0; Component < Parameter.Columns && Component < 4; Component++)
            {
                if (Parameter.Written[Component])
                    continue;

                if (Node->Kind == HcNodeOutput)
                {
                    Warning(HC_GRAPH_W_OUTPUT_UNINITIALIZED,
                            HC_FLG "CreateModuleInstance: uninitialized shader output signature parameter #%u, "
                            "component '%c'",
                            Parameter.Index, HcComponentNames[Component]);
                }
                else
                {
                    Warning(HC_GRAPH_W_UNINITIALIZED,
                            HC_FLG "CreateModuleInstance: uninitialized parameter #%u component '%c' passed to function "
                            "'%s::%s' at call site #%u",
                            Parameter.Index, HcComponentNames[Component], Node->Namespace.c_str(), Node->Function.c_str(),
                            Node->Index);
                }
            }
        }
    }

    Created = new (std::nothrow) HcBoundModule(HcInstanceGraph);
    if (Created == nullptr)
        return E_OUTOFMEMORY;

    Created->Graph = this;
    AddRef();
    Instantiated = TRUE;
    *Instance = Created;
    return S_OK;
}

static VOID
HcAppend(
    _Inout_ std::string* Text,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Format);
    *Text += HcFormatV(Format, Arguments);
    va_end(Arguments);
}

static PCSTR
HcTypeName(
    _In_ D3D_SHADER_VARIABLE_TYPE Type)
{
    switch (Type)
    {
        case D3D_SVT_VOID:
            return "void";
        case D3D_SVT_BOOL:
            return "bool";
        case D3D_SVT_INT:
            return "int";
        case D3D_SVT_FLOAT:
            return "float";
        case D3D_SVT_UINT:
            return "uint";
        case D3D_SVT_UINT8:
            return "min8uint";
        case D3D_SVT_MIN10FLOAT:
            return "min10float";
        case D3D_SVT_MIN16FLOAT:
            return "min16float";
        case D3D_SVT_MIN12INT:
            return "min12int";
        case D3D_SVT_MIN16INT:
            return "min16int";
        case D3D_SVT_MIN16UINT:
            return "min16uint";
        default:
            return "<unknown type>";
    }
}

/* Matrix sizes are printed rows first; column major ones keep their register layout swapped */
static VOID
HcAppendType(
    _Inout_ std::string* Text,
    _In_ const HC_GRAPH_PARAMETER* Parameter)
{
    if (Parameter->Class == D3D_SVC_MATRIX_ROWS)
        *Text += "row_major ";

    *Text += HcTypeName(Parameter->Type);
    switch (Parameter->Class)
    {
        case D3D_SVC_SCALAR:
            break;
        case D3D_SVC_VECTOR:
            HcAppend(Text, "%u", Parameter->Columns);
            break;
        case D3D_SVC_MATRIX_ROWS:
            HcAppend(Text, "%ux%u", Parameter->Rows, Parameter->Columns);
            break;
        case D3D_SVC_MATRIX_COLUMNS:
            HcAppend(Text, "%ux%u", Parameter->Columns, Parameter->Rows);
            break;
        default:
            *Text += "<unknown class>";
            break;
    }
}

static PCSTR
HcInterpolationName(
    _In_ D3D_INTERPOLATION_MODE Mode)
{
    switch (Mode)
    {
        case D3D_INTERPOLATION_UNDEFINED:
        case D3D_INTERPOLATION_LINEAR:
            return "";
        case D3D_INTERPOLATION_CONSTANT:
            return "nointerpolation ";
        case D3D_INTERPOLATION_LINEAR_CENTROID:
            return "centroid ";
        case D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE:
            return "noperspective ";
        case D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_CENTROID:
            return "noperspective centroid ";
        case D3D_INTERPOLATION_LINEAR_SAMPLE:
            return "sample ";
        case D3D_INTERPOLATION_LINEAR_NOPERSPECTIVE_SAMPLE:
            return "noperspective sample ";
        default:
            return "<unknown interpolation> ";
    }
}

static VOID
HcAppendParameterType(
    _Inout_ std::string* Text,
    _In_ const HC_GRAPH_PARAMETER* Parameter,
    _In_ UINT Flags)
{
    if (Parameter->Type == D3D_SVT_VOID)
    {
        *Text += "void";
        return;
    }

    if ((Flags & (D3D_PF_IN | D3D_PF_OUT)) == (D3D_PF_IN | D3D_PF_OUT))
        *Text += "inout ";
    else if (Flags & D3D_PF_IN)
        *Text += "in ";
    else if (Flags & D3D_PF_OUT)
        *Text += "out ";

    *Text += HcInterpolationName(Parameter->Interpolation);
    HcAppendType(Text, Parameter);
}

static VOID
HcAppendParameterName(
    _Inout_ std::string* Text,
    _In_ const HC_GRAPH_PARAMETER* Parameter,
    _In_ BOOL WithSemantic)
{
    if (!Parameter->HasName)
        return;

    *Text += Parameter->Name;
    if (WithSemantic && Parameter->HasSemantic)
        HcAppend(Text, " : %s", Parameter->Semantic.c_str());
}

/* Signature values use the parameter names, call values are named after their call site */
static VOID
HcAppendValueName(
    _Inout_ std::string* Text,
    _In_ const HC_GRAPH_PARAMETER* Parameter)
{
    const HcGraphNode* Node = Parameter->Node;

    if (Node->Kind != HcNodeCall)
        HcAppendParameterName(Text, Parameter, FALSE);
    else if (!Node->Namespace.empty())
        HcAppend(Text, "%s_%s_n%u_%u", Node->Namespace.c_str(), Node->Function.c_str(), Node->Index, Parameter->Index);
    else
        HcAppend(Text, "%s_n%u_%u", Node->Function.c_str(), Node->Index, Parameter->Index);
}

/* Prints the components unless they are the whole value in order */
static VOID
HcAppendSwizzle(
    _Inout_ std::string* Text,
    _In_reads_(Count) const BYTE* Components,
    _In_ UINT Count,
    _In_ UINT Columns)
{
    BOOL Needed = Count != Columns;

    for (UINT Index = 0; Index < Count; Index++)
    {
        if (Components[Index] != Index)
            Needed = TRUE;
    }

    if (!Needed)
        return;

    *Text += '.';
    for (UINT Index = 0; Index < Count; Index++)
        *Text += HcComponentNames[Components[Index]];
}

static VOID
HcAppendCopies(
    _Inout_ std::string* Text,
    _In_ const HC_GRAPH_PARAMETER* Parameter)
{
    for (const HC_GRAPH_EDGE* Edge : Parameter->Incoming)
    {
        *Text += "    ";
        HcAppendValueName(Text, Parameter);
        HcAppendSwizzle(Text, Edge->DestinationComponents, Edge->Count, Parameter->Columns);
        *Text += " = ";
        HcAppendValueName(Text, Edge->Source);
        HcAppendSwizzle(Text, Edge->SourceComponents, Edge->Count, Edge->Source->Columns);
        *Text += ";\n";
    }
}

/* Declares each called function once, at its last call site before the final node */
static VOID
HcAppendPrototypes(
    _Inout_ std::string* Text,
    _In_ const std::vector<HcGraphNode*>& Nodes)
{
    for (SIZE_T Index = 1; Index + 1 < Nodes.size(); Index++)
    {
        const HcGraphNode* Node = Nodes[Index];
        BOOL Repeated = FALSE;

        for (SIZE_T Later = Index + 1; Later + 1 < Nodes.size(); Later++)
        {
            if (Nodes[Later]->Namespace == Node->Namespace && Nodes[Later]->Function == Node->Function)
                Repeated = TRUE;
        }

        if (Repeated)
            continue;

        if (!Node->Namespace.empty())
            HcAppend(Text, "namespace %s\n{    \n", Node->Namespace.c_str());

        HcAppendType(Text, &Node->Parameters[0]);
        HcAppend(Text, " %s(", Node->Function.c_str());
        for (SIZE_T Slot = 1; Slot < Node->Parameters.size(); Slot++)
        {
            HcAppendParameterType(Text, &Node->Parameters[Slot], Node->Parameters[Slot].Flags);
            *Text += " ";
            HcAppendParameterName(Text, &Node->Parameters[Slot], FALSE);
            if (Slot + 1 != Node->Parameters.size())
                *Text += ", ";
        }

        *Text += ");\n";
        if (!Node->Namespace.empty())
            *Text += "}\n";
    }
}

static VOID
HcAppendSignature(
    _Inout_ std::string* Text,
    _In_ const HcGraphNode* Node,
    _In_ UINT Flags)
{
    for (SIZE_T Slot = 1; Slot < Node->Parameters.size(); Slot++)
    {
        HcAppendParameterType(Text, &Node->Parameters[Slot], Flags);
        *Text += " ";
        HcAppendParameterName(Text, &Node->Parameters[Slot], TRUE);
        if (Slot + 1 != Node->Parameters.size())
            *Text += ", ";
    }
}

static VOID
HcAppendCall(
    _Inout_ std::string* Text,
    _In_ const HcGraphNode* Node)
{
    for (const HC_GRAPH_PARAMETER& Parameter : Node->Parameters)
    {
        *Text += "    ";
        HcAppendType(Text, &Parameter);
        *Text += " ";
        HcAppendValueName(Text, &Parameter);
        *Text += ";\n";
        if (Parameter.Flags & D3D_PF_IN)
            HcAppendCopies(Text, &Parameter);
    }

    *Text += "    ";
    if (Node->Parameters[0].Type != D3D_SVT_VOID)
    {
        HcAppendValueName(Text, &Node->Parameters[0]);
        *Text += " = ";
    }

    HcAppend(Text, "%s::%s(", Node->Namespace.c_str(), Node->Function.c_str());
    for (SIZE_T Slot = 1; Slot < Node->Parameters.size(); Slot++)
    {
        HcAppendValueName(Text, &Node->Parameters[Slot]);
        if (Slot + 1 != Node->Parameters.size())
            *Text += ", ";
    }

    *Text += ");\n";
}

STDMETHODIMP
HcCallGraph::GenerateHlsl(
    _In_ UINT Flags,
    _COM_Outptr_ ID3DBlob** Buffer)
{
    HcScopedLock Guard(&Lock);
    const HcGraphNode* Output;
    std::string Text;

    if (Buffer == nullptr)
        return E_INVALIDARG;

    if (Nodes.empty())
        return HcCreateBlobFrom("void main()\n{\n}\n", sizeof("void main()\n{\n}\n"), Buffer);

    HcAppendPrototypes(&Text, Nodes);

    /* The signatures become the parameters of main, the output one only once it is set */
    Text += "\nvoid main(";
    HcAppendSignature(&Text, Nodes.front(), D3D_PF_IN);
    Output = Nodes.back()->Kind == HcNodeOutput && Nodes.back()->Parameters.size() > 1 ? Nodes.back() : nullptr;
    if (Output != nullptr)
    {
        if (Nodes.front()->Parameters.size() > 1)
            Text += ", ";

        HcAppendSignature(&Text, Output, D3D_PF_OUT);
    }

    Text += ")\n{\n";
    for (SIZE_T Index = 1; Index < Nodes.size() && Nodes[Index]->Kind != HcNodeOutput; Index++)
        HcAppendCall(&Text, Nodes[Index]);

    if (Output != nullptr)
    {
        for (SIZE_T Slot = 1; Slot < Output->Parameters.size(); Slot++)
            HcAppendCopies(&Text, &Output->Parameters[Slot]);
    }

    Text += "}\n";
    return HcCreateBlobFrom(Text.c_str(), Text.size() + 1, Buffer);
}

extern "C"
HRESULT
WINAPI
D3DCreateFunctionLinkingGraph(
    _In_ UINT uFlags,
    _Out_ ID3D11FunctionLinkingGraph** ppFunctionLinkingGraph)
{
    if (ppFunctionLinkingGraph == nullptr || uFlags != 0)
        return E_INVALIDARG;

    *ppFunctionLinkingGraph = new (std::nothrow) HcCallGraph();
    if (*ppFunctionLinkingGraph == nullptr)
        return E_OUTOFMEMORY;

    return S_OK;
}
