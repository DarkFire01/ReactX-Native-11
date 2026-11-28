/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DPreprocess
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "preproc.hpp"

#include <strsafe.h>

#define HC_PREPROCESS_INDENT 4

/* Directive lines are built in fixed buffers; one that does not fit fails the call */
static HRESULT
HcAppendLine(
    _Inout_ std::string& Text,
    _In_ const std::string& Line,
    _In_ size_t Room)
{
    if (Line.size() >= Room)
        return STRSAFE_E_INSUFFICIENT_BUFFER;

    Text += Line;
    return S_OK;
}

/* Writes the source back out as text with #line markers, blocks indented by braces */
class HcTextWriter
{
public:
    explicit HcTextWriter(_Inout_ HcPreprocessor& Source) : Pp(Source) {}

    HRESULT Run(VOID);
    std::string Text;

private:
    HRESULT Place(_In_ const HC_PP_TOKEN& Token);
    VOID Indent(VOID) { Text.append(Depth, ' '); }
    HRESULT ReportPragmas(VOID);

    HcPreprocessor& Pp;
    INT File = -1;
    UINT Line = 1;
    UINT NextLine = 1;
    UINT Depth = 0;
    UINT PackMatrix = HC_PACK_MATRIX_DEFAULT;
    const HC_PRAGMA_RULE* Rule = nullptr;
};

/* Starts a new output line when a token comes from another file or line */
HRESULT
HcTextWriter::Place(
    _In_ const HC_PP_TOKEN& Token)
{
    if (Token.FileIndex == File && Token.Line == Line)
        return S_OK;

    if (!Text.empty())
        Text += '\n';

    if (Token.FileIndex != File)
    {
        HRESULT hr;

        if (Token.File == nullptr)
            return E_INVALIDARG;

        hr = HcAppendLine(Text, HcFormat("#line %u %s\n", Token.Line, HcQuotedFileName(Token.File->c_str()).c_str()), 0x200);
        if (FAILED(hr))
            return hr;
    }
    else if (Line != Token.Line - 1)
    {
        Text += HcFormat("#line %u\n", Token.Line);
    }

    Indent();
    File = Token.FileIndex;
    Line = Token.Line;
    NextLine = Token.Line;
    return S_OK;
}

/* A pragma seen since the last token shows up as its new state, counted as an output line */
HRESULT
HcTextWriter::ReportPragmas(VOID)
{
    const HC_PRAGMA_RULE* Newest;
    HRESULT hr;

    if (!Pp.TakePragmaSeen())
        return S_OK;

    if (Pp.GetPackMatrix() != PackMatrix)
    {
        if (Pp.GetPackMatrix() == HC_PACK_MATRIX_ROW)
            Text += "#pragma pack_matrix(row_major)\n";
        else if (Pp.GetPackMatrix() == HC_PACK_MATRIX_COLUMN)
            Text += "#pragma pack_matrix(column_major)\n";
        else
            Text += "#pragma pack_matrix()\n";

        NextLine++;
        PackMatrix = Pp.GetPackMatrix();
    }

    Newest = Pp.GetNewestRule();
    if (Newest == Rule)
        return S_OK;

    if (Newest != nullptr)
    {
        hr = HcAppendLine(Text,
                          HcFormat("#pragma ruledisable \"%s\"\n", Newest->Text != nullptr ? Newest->Text->c_str() : "(null)"),
                          0xFF);
        if (FAILED(hr))
            return hr;
        NextLine++;
    }

    Rule = Newest;
    return S_OK;
}

HRESULT
HcTextWriter::Run(VOID)
{
    HRESULT hr;

    for (;;)
    {
        HC_PP_TOKEN Token;

        hr = Pp.NextRaw(Token);
        if (FAILED(hr))
            return hr;
        if (Token.Kind == HcPpEnd)
            break;

        hr = Place(Token);
        if (FAILED(hr))
            return hr;

        if (Token.Kind == HcPpNewLine)
        {
            Text += '\n';
            Indent();
            NextLine = ++Line;
            continue;
        }

        hr = ReportPragmas();
        if (FAILED(hr))
            return hr;

        if (Token.Length != 0)
        {
            if (Token.Text[0] == '{')
            {
                Depth += HC_PREPROCESS_INDENT;
            }
            else if (Token.Text[0] == '}' && Depth >= HC_PREPROCESS_INDENT && Text.size() > HC_PREPROCESS_INDENT)
            {
                /* A closing brace that starts a line takes back the indent written before it */
                if (Text.compare(Text.size() - HC_PREPROCESS_INDENT, HC_PREPROCESS_INDENT, "    ") == 0)
                    Text.resize(Text.size() - HC_PREPROCESS_INDENT);
                Depth -= HC_PREPROCESS_INDENT;
            }

            Text.append(Token.Text, Token.Length);
            Text += ' ';
        }
        else if (Token.Kind == HcPpIntLiteral || Token.Kind == HcPpUint)
        {
            Text += HcFormat("0x%x ", (UINT)Token.Value);
        }

        Line = NextLine;
    }

    Text += '\0';
    return S_OK;
}

/* Pragma defs and every warning a pragma left changed go in front of the text */
static HRESULT
HcPragmaHeader(
    _In_ HcPreprocessor& Pp,
    _Out_ std::string& Header)
{
    HRESULT hr;

    Header.clear();
    for (const HC_PRAGMA_DEF& Def : Pp.GetPragmaDefs())
    {
        hr = HcAppendLine(Header,
                          HcFormat("#pragma def (%s, %s, %s, %s, %s, %s)\n", Def.Target->c_str(), Def.Register->c_str(),
                                   HcFormatFloat(Def.Values[0]).c_str(), HcFormatFloat(Def.Values[1]).c_str(),
                                   HcFormatFloat(Def.Values[2]).c_str(), HcFormatFloat(Def.Values[3]).c_str()),
                          0x200);
        if (FAILED(hr))
            return hr;
    }

    for (const auto& Entry : Pp.GetDiagnostics().GetWarningTable())
    {
        UINT Level = Entry.second & HC_WARNING_LEVEL_MASK;

        if (Entry.second & HC_WARNING_ONCE)
            Header += HcFormat("#pragma warning (once:%d)\n", Entry.first);
        if (Level == HC_WARNING_LEVEL_ERROR)
            Header += HcFormat("#pragma warning (error:%d)\n", Entry.first);
        else if (Level == 0)
            Header += HcFormat("#pragma warning (disable:%d)\n", Entry.first);
    }

    return S_OK;
}

extern "C"
HRESULT
WINAPI
D3DPreprocess(
    _In_reads_bytes_(SrcDataSize) LPCVOID pSrcData,
    _In_ SIZE_T SrcDataSize,
    _In_opt_ LPCSTR pSourceName,
    _In_opt_ const D3D_SHADER_MACRO* pDefines,
    _In_opt_ ID3DInclude* pInclude,
    _Out_ ID3DBlob** ppCodeText,
    _Out_opt_ ID3DBlob** ppErrorMsgs)
{
    HC_PREPROCESS_INPUT Input;
    HcDiagnostics Diag;
    HRESULT hr;

    if (pSrcData == nullptr || ppCodeText == nullptr)
        return E_INVALIDARG;

    Input.Source = pSrcData;
    Input.SourceSize = SrcDataSize;
    Input.SourceName = pSourceName;
    Input.Defines = pDefines;
    Input.Include = pInclude;

    HcPreprocessor Pp(Diag);

    /* Failures this early leave both outputs alone */
    hr = Pp.Initialize(Input);
    if (FAILED(hr))
        return hr;

    if (Diag.GetErrorCount() != 0)
    {
        hr = HC_E_COMPILE_FAILED;
    }
    else
    {
        HcTextWriter Writer(Pp);
        std::string Header;

        hr = Writer.Run();
        if (SUCCEEDED(hr))
            hr = HcPragmaHeader(Pp, Header);
        if (SUCCEEDED(hr))
        {
            hr = Pp.Finish();
            if (SUCCEEDED(hr))
            {
                Header += Writer.Text;
                hr = HcCreateBlobFrom(Header.data(), Header.size(), ppCodeText);
            }
        }
    }

    if (ppErrorMsgs != nullptr)
        Diag.ToBlob(ppErrorMsgs);
    return hr;
}
