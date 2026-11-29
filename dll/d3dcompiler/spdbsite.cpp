/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Source positions lowering attaches to instructions for debug information
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "ir.hpp"

/* The expression a statement reports next to its own span */
static HC_LOCATION
HcSiteExpression(
    _In_ const HC_STMT* Stmt,
    _In_ const HC_LOCATION& Whole)
{
    switch (Stmt->Kind)
    {
        case HcStmtExpr:
            return Stmt->Expr != nullptr ? Stmt->Expr->Location : Whole;

        case HcStmtDecl:
            for (const HC_VARIABLE* Variable : Stmt->Variables)
            {
                if (Variable->Init != nullptr)
                    return Variable->Init->Location;
            }
            return Whole;

        case HcStmtIf:
        case HcStmtWhile:
        case HcStmtDo:
        case HcStmtFor:
        case HcStmtSwitch:
            return Stmt->Condition != nullptr ? Stmt->Condition->Location : Whole;

        case HcStmtReturn:
            return Stmt->Expr != nullptr ? Stmt->Expr->Location : Whole;

        default:
            return Whole;
    }
}

static UINT
HcAddSite(
    _Inout_ HcIr& Ir,
    _In_ const HC_LOCATION& Statement,
    _In_ const HC_LOCATION& Expression)
{
    HC_IR_SITE Site;

    Site.Statement = Statement;
    Site.Expression = Expression;
    Site.Function = Ir.SiteFunction;
    Site.Caller = Ir.SiteCaller;
    Ir.Sites.push_back(Site);
    return (UINT)Ir.Sites.size() - 1;
}

HcSiteScope::HcSiteScope(
    _Inout_ HcIr& Ir,
    _In_ const HC_STMT* Stmt)
    : Owner(Ir), Saved(Ir.Site)
{
    HC_LOCATION Whole;

    /* Blocks hand the position on to the statements they hold */
    if (Stmt->Kind == HcStmtBlock || Stmt->Kind == HcStmtEmpty)
        return;

    Whole = Stmt->HeaderLocation.Line != 0 ? Stmt->HeaderLocation : Stmt->Location;
    Ir.Site = HcAddSite(Ir, Whole, HcSiteExpression(Stmt, Whole));
}

HcExprScope::HcExprScope(
    _Inout_ HcIr& Ir,
    _In_ const HC_EXPR* Expr)
    : Owner(Ir), Saved(Ir.Site)
{
    const HC_LOCATION& Where = Expr->Location;
    HC_IR_SITE Site;

    /* Conversions the compiler inserted belong to the expression that needed them */
    if (Ir.Site == HC_NONE || Where.Line == 0 || (Expr->Kind == HcExprCast && Expr->Inserted))
        return;

    Site = Ir.Sites[Ir.Site];
    if (Site.Expression.Line == Where.Line && Site.Expression.Column == Where.Column &&
        Site.Expression.EndLine == Where.EndLine && Site.Expression.EndColumn == Where.EndColumn)
        return;

    Site.Expression = Where;
    Ir.Sites.push_back(Site);
    Ir.Site = (UINT)Ir.Sites.size() - 1;
}

HcCallScope::HcCallScope(
    _Inout_ HcIr& Ir,
    _In_ HC_FUNCTION* Callee)
    : Owner(Ir), Site(Ir.Site), Caller(Ir.SiteCaller), Function(Ir.SiteFunction)
{
    /* Each call gets a copy of the calling statement, so two calls in one statement stay apart */
    if (Ir.Site != HC_NONE)
    {
        HC_IR_SITE Call = Ir.Sites[Ir.Site];

        Ir.Sites.push_back(Call);
        Ir.SiteCaller = (UINT)Ir.Sites.size() - 1;
    }
    Ir.SiteFunction = Callee;
}

HcCallScope::~HcCallScope(VOID)
{
    Owner.Site = Site;
    Owner.SiteCaller = Caller;
    Owner.SiteFunction = Function;
}

VOID
HcSiteAtEnd(
    _Inout_ HcIr& Ir,
    _In_ const HC_STMT* Stmt)
{
    HC_LOCATION End = Stmt->Location;

    End.Line = End.EndLine;
    End.Column = End.EndColumn;
    Ir.Site = HcAddSite(Ir, End, End);
}

VOID
HcBindDebugValues(
    _Inout_ HcIr& Ir,
    _In_opt_ const HC_VARIABLE* Variable,
    _In_opt_ const HC_FUNCTION* ReturnOf,
    _In_ const std::vector<UINT>& Values)
{
    HC_IR_BINDING Binding;

    Binding.Variable = Variable;
    Binding.ReturnOf = ReturnOf;
    Binding.Frame = Ir.SiteCaller;
    Binding.Values = Values;
    Ir.Bindings.push_back(Binding);
}

UINT
HcReturnSite(
    _Inout_ HcIr& Ir,
    _In_ const HC_STMT* Stmt)
{
    return HcAddSite(Ir, Stmt->Location, Stmt->Location);
}
