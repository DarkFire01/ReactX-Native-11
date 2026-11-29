/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HLSL parser and semantic checks shared state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "hlsl.hpp"

/* What a name in scope stands for */
struct HC_SYMBOL
{
    const HC_TYPE* Type = nullptr;
    HC_VARIABLE* Variable = nullptr;
    std::vector<HC_FUNCTION*> Functions;
};

/* Qualifiers read in front of a declaration */
struct HC_DECL_SPEC
{
    UINT Storage = 0;
    UINT TypeModifiers = 0;
    BOOL Inline = FALSE;
    const HC_TYPE* Type = nullptr;
    HC_LOCATION Location;
};

/* Attributes in brackets in front of a statement or function */
struct HC_ATTRIBUTE
{
    std::string Name;
    std::vector<HC_EXPR*> Args;
    std::vector<std::string> Strings;
    HC_LOCATION Location;
};

/* How a conversion is checked */
enum HC_CONVERT
{
    HcConvertImplicit,
    HcConvertExplicit,
    HcConvertArgument,
    HcConvertReturn,
};

class HcParser
{
public:
    HcParser(_Inout_ HcPreprocessor& Preprocessor, _Inout_ HcDiagnostics& Diagnostics, _Inout_ HcProgram& Prog);

    BOOL Run(VOID);

    /* Tokens */
    const HC_TOKEN& Peek(_In_ UINT Ahead = 0);
    VOID Advance(VOID);
    BOOL IsPunct(_In_z_ PCSTR Text, _In_ UINT Ahead = 0);
    BOOL IsWord(_In_z_ PCSTR Text, _In_ UINT Ahead = 0);
    BOOL AcceptPunct(_In_z_ PCSTR Text);
    BOOL AcceptWord(_In_z_ PCSTR Text);
    BOOL ExpectPunct(_In_z_ PCSTR Text);
    VOID SyntaxError(VOID);
    VOID UnknownTypeError(_In_ BOOL Local);
    HC_LOCATION Here(VOID);
    HC_LOCATION SpanFrom(_In_ const HC_LOCATION& Start) const;
    HC_LOCATION SpanAt(_In_ const HC_LOCATION& Start, _In_ const HC_LOCATION& Point) const;
    BOOL Failed(VOID) const { return Fatal; }

    /* Scopes */
    VOID PushScope(VOID);
    VOID PopScope(VOID);
    HC_SYMBOL* Lookup(_In_ const std::string& Name);
    HC_SYMBOL* LookupLocal(_In_ const std::string& Name);
    HC_SYMBOL& Declare(_In_ const std::string& Name);
    BOOL IsTypeStart(_In_ UINT Ahead);
    const HC_TYPE* BuiltinType(_In_ const std::string& Name);

    /* Declarations */
    VOID ParseTopLevel(VOID);
    BOOL ParseDeclSpec(_Out_ HC_DECL_SPEC& Spec, _In_ BOOL Required);
    const HC_TYPE* ParseType(VOID);
    const HC_TYPE* ParseStructBody(_In_ const std::string& Name, _In_ const HC_LOCATION& Location, _In_ UINT Kind);
    VOID ParseBuffer(_In_ BOOL Texture);
    VOID ParseTypedef(VOID);
    VOID ParseDeclarators(_In_ const HC_DECL_SPEC& Spec, _In_ HC_VAR_KIND Kind, _Inout_opt_ HC_STMT* Into,
                          _In_opt_ HC_BUFFER* Buffer);
    VOID ParseFunction(_In_ const HC_DECL_SPEC& Spec, _In_ const std::string& Name, _In_ const HC_LOCATION& NameLocation,
                       _In_ std::vector<HC_ATTRIBUTE>& Attributes);
    BOOL ParseParameter(_Out_ HC_VARIABLE*& Parameter);
    const HC_TYPE* ParseArraySuffix(_In_ const HC_TYPE* Type);
    VOID ParseSemanticsAndRegisters(_Inout_ HC_SEMANTIC* Semantic, _Inout_opt_ HC_BINDING* Binding);
    VOID ParseAnnotations(_In_opt_ const VOID* Owner = nullptr);
    VOID ParseAttributes(_Inout_ std::vector<HC_ATTRIBUTE>& Attributes);
    HC_EXPR* ParseInitializer(VOID);
    VOID FinishGlobal(_Inout_ HC_VARIABLE* Variable, _In_opt_ HC_BUFFER* Buffer);

    /* Statements */
    HC_STMT* ParseStatement(VOID);
    HC_STMT* ParseBlock(VOID);
    HC_STMT* ParseLocalDeclaration(VOID);

    /* Expressions */
    HC_EXPR* ParseExpression(VOID);
    HC_EXPR* ParseAssignment(VOID);
    HC_EXPR* ParseConditional(VOID);
    HC_EXPR* ParseBinary(_In_ UINT Level);
    HC_EXPR* ParseUnary(VOID);
    HC_EXPR* ParsePostfix(_In_ HC_EXPR* Base, _In_ const HC_LOCATION& Start);
    HC_EXPR* ParsePrimary(VOID);
    BOOL ParseArguments(_Out_ std::vector<HC_EXPR*>& Args);

    /* Semantic checks, sema.cpp */
    HC_EXPR* MakeError(_In_ const HC_LOCATION& Location);
    HC_EXPR* MakeConstant(_In_ const HC_TYPE* Type, _In_ const std::vector<HC_SCALAR>& Value, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeInt(_In_ INT Value, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeVariable(_In_ HC_VARIABLE* Variable, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeUnary(_In_ HC_OP Op, _In_ HC_EXPR* Operand, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeBinary(_In_ HC_OP Op, _In_ HC_EXPR* Left, _In_ HC_EXPR* Right, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeAssign(_In_ HC_OP Op, _In_ HC_EXPR* Target, _In_ HC_EXPR* Value, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeConditional(_In_ HC_EXPR* Condition, _In_ HC_EXPR* Left, _In_ HC_EXPR* Right,
                             _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeCast(_In_ const HC_TYPE* Type, _In_ HC_EXPR* Value, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeConstruct(_In_ const HC_TYPE* Type, _In_ std::vector<HC_EXPR*>& Args, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeMember(_In_ HC_EXPR* Base, _In_ const std::string& Name, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeIndex(_In_ HC_EXPR* Base, _In_ HC_EXPR* Index, _In_ const HC_LOCATION& Location);
    HC_EXPR* MakeCall(_In_ const std::string& Name, _In_ std::vector<HC_EXPR*>& Args, _In_ const HC_LOCATION& Location,
                      _In_ const HC_LOCATION& NameLocation);
    HC_EXPR* MakeMethod(_In_ HC_EXPR* Object, _In_ const std::string& Name, _In_ std::vector<HC_EXPR*>& Args,
                        _In_ const HC_LOCATION& Location);
    HC_EXPR* ResolveCall(_In_ const std::vector<HC_FUNCTION*>& Candidates, _In_ const std::string& Name,
                         _In_ std::vector<HC_EXPR*>& Args, _In_ const HC_LOCATION& Location, _In_opt_ HC_EXPR* Object);
    HC_FUNCTION* FindMethods(_In_ HC_STRUCT* Struct, _In_ const std::string& Name, _Out_ std::vector<HC_FUNCTION*>& Found);
    BOOL HasField(_In_ HC_STRUCT* Struct, _In_ const std::string& Name);
    HC_EXPR* MakeIntrinsic(_In_ const std::string& Name, _In_ std::vector<HC_EXPR*>& Args, _In_ const HC_LOCATION& Location,
                           _Out_ BOOL* Found);
    HC_EXPR* MakeComma(_In_ HC_EXPR* Left, _In_ HC_EXPR* Right, _In_ const HC_LOCATION& Location);
    HC_EXPR* Convert(_In_ HC_EXPR* Value, _In_ const HC_TYPE* Type, _In_ HC_CONVERT How, _In_ const HC_LOCATION& Location,
                     _In_opt_z_ PCSTR Context);
    HC_EXPR* ConvertInitializer(_In_ HC_EXPR* Value, _In_ const HC_TYPE* Type, _In_ const HC_LOCATION& Location);
    HC_EXPR* ToCondition(_In_ HC_EXPR* Value);
    BOOL CanConvert(_In_ const HC_TYPE* From, _In_ const HC_TYPE* To, _In_ BOOL Explicit);
    UINT ConversionCost(_In_ const HC_TYPE* From, _In_ const HC_TYPE* To);
    BOOL Evaluate(_In_ HC_EXPR* Expr, _Out_ std::vector<HC_SCALAR>& Value);
    BOOL EvaluateInt(_In_ HC_EXPR* Expr, _Out_ INT* Value);
    BOOL CheckLValue(_In_ HC_EXPR* Target, _In_ const HC_LOCATION& Location);
    const HC_TYPE* ArithmeticType(_In_ const HC_TYPE* Left, _In_ const HC_TYPE* Right, _In_ const HC_LOCATION& Location,
                                  _In_opt_z_ PCSTR Context, _In_ BOOL Warn);

    HcPreprocessor& Pp;
    HcDiagnostics& Diag;
    HcProgram& Program;

    std::deque<HC_TOKEN> Ahead;
    HC_TOKEN Current;
    HC_TOKEN EndToken;
    HC_LOCATION LastEnd;
    BOOL Fatal = FALSE;
    /* Undeclared identifiers end the compile once their statement is done, like the reference */
    UINT Undeclared = 0;
    BOOL EndSeen = FALSE;
    /* Register spaces before shader model 5.1 are reported once */
    BOOL SpaceReported = FALSE;
    UINT PackMatrix = HC_PACK_MATRIX_DEFAULT;
    BOOL LocalSeen = FALSE;

    std::vector<std::unordered_map<std::string, HC_SYMBOL>> Scopes;
    HC_FUNCTION* CurrentFunction = nullptr;
    /* The class or interface whose body is being parsed */
    HC_STRUCT* CurrentClass = nullptr;
    UINT LoopDepth = 0;
    UINT SwitchDepth = 0;
    UINT GlobalOrder = 0;
};
