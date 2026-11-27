/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Heap, time, arithmetic, random numbers and the tracing exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfplat.hpp"

#include <bcrypt.h>
#include <intrin.h>

/* What MFllMulDiv returns when the quotient does not fit, by its sign */
#define MP_MULDIV_POSITIVE_LIMIT    0x7FFFFFFFFFFFFFFFLL
#define MP_MULDIV_NEGATIVE_LIMIT    static_cast<LONGLONG>(0x8000000000000000ULL)

EXTERN_C
PVOID
WINAPI
MFHeapAlloc(
    _In_ SIZE_T nSize,
    _In_ ULONG dwFlags,
    _In_opt_ char* pszFile,
    _In_ int line,
    _In_ EAllocationType eat)
{
    UNREFERENCED_PARAMETER(pszFile);
    UNREFERENCED_PARAMETER(line);
    UNREFERENCED_PARAMETER(eat);

    return HeapAlloc(GetProcessHeap(), dwFlags, nSize);
}

EXTERN_C
VOID
WINAPI
MFHeapFree(
    _In_opt_ PVOID pv)
{
    if (pv != nullptr)
        HeapFree(GetProcessHeap(), 0, pv);
}

/* The unsigned magnitude of a signed value, which holds the most negative one as well */
static
inline
ULONGLONG
MpMagnitude(
    _In_ LONGLONG Value)
{
    return Value < 0 ? 0 - static_cast<ULONGLONG>(Value) : static_cast<ULONGLONG>(Value);
}

/*
 * (a * b + d) / c with a 128 bit intermediate, truncated toward zero. A quotient that
 * does not fit, or a zero divisor, gives the limit on the side of the result's sign.
 */
EXTERN_C
LONGLONG
WINAPI
MFllMulDiv(
    _In_ LONGLONG a,
    _In_ LONGLONG b,
    _In_ LONGLONG c,
    _In_ LONGLONG d)
{
    ULONGLONG ProductHigh;
    ULONGLONG ProductLow;
    ULONGLONG AddendHigh;
    ULONGLONG AddendLow;
    ULONGLONG Divisor;
    ULONGLONG Quotient;
    ULONGLONG Remainder;
    BOOLEAN Negative;
    UCHAR Carry;

    ProductLow = _umul128(MpMagnitude(a), MpMagnitude(b), &ProductHigh);
    Negative = (a < 0) != (b < 0);

    /* The addend joins the magnitude with the sign it has relative to the product */
    AddendLow = static_cast<ULONGLONG>(Negative ? 0 - static_cast<ULONGLONG>(d) : static_cast<ULONGLONG>(d));
    AddendHigh = ((d < 0) != Negative && d != 0) ? ~0ULL : 0;
    Carry = _addcarry_u64(0, ProductLow, AddendLow, &ProductLow);
    _addcarry_u64(Carry, ProductHigh, AddendHigh, &ProductHigh);

    if ((ProductHigh & 0x8000000000000000ULL) != 0)
    {
        Negative = !Negative;
        ProductLow = ~ProductLow;
        ProductHigh = ~ProductHigh;
        Carry = _addcarry_u64(0, ProductLow, 1, &ProductLow);
        _addcarry_u64(Carry, ProductHigh, 0, &ProductHigh);
    }

    if (c < 0)
        Negative = !Negative;
    Divisor = MpMagnitude(c);
    if (Divisor <= ProductHigh)
        return Negative ? MP_MULDIV_NEGATIVE_LIMIT : MP_MULDIV_POSITIVE_LIMIT;

    Quotient = _udiv128(ProductHigh, ProductLow, Divisor, &Remainder);
    return Negative ? static_cast<LONGLONG>(0 - Quotient) : static_cast<LONGLONG>(Quotient);
}

/* The performance counter in 100ns units */
STDAPI_(MFTIME)
MFGetSystemTime(VOID)
{
    LARGE_INTEGER Counter;
    LARGE_INTEGER Frequency;

    if (!QueryPerformanceCounter(&Counter) || !QueryPerformanceFrequency(&Frequency))
        return 0;
    return MFllMulDiv(Counter.QuadPart, 10000000, Frequency.QuadPart, 0);
}

EXTERN_C
HRESULT
WINAPI
MFGetRandomNumber(
    _Out_writes_bytes_(Size) BYTE* Buffer,
    _In_ DWORD Size)
{
    NTSTATUS Status;

    if (Buffer == nullptr || Size == 0)
        return E_INVALIDARG;

    Status = BCryptGenRandom(nullptr, Buffer, Size, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return Status >= 0 ? S_OK : HRESULT_FROM_NT(Status);
}

/* Zero turns the minimum off, anything else rounds up to a power of two */
EXTERN_C
HRESULT
WINAPI
MFSetMinimumMemoryAlignment(
    _In_ DWORD Alignment)
{
    DWORD Rounded = 0;

    if (Alignment != 0)
    {
        Rounded = 1;
        while (Rounded < Alignment && Rounded != 0)
            Rounded <<= 1;
    }
    MpMinimumAlignment = Rounded;
    return S_OK;
}

EXTERN_C
BOOL
WINAPI
MFPlatformBigEndian(VOID)
{
    return FALSE;
}

EXTERN_C
BOOL
WINAPI
MFPlatformLittleEndian(VOID)
{
    return TRUE;
}

/* The tracing hooks report to ETW on Windows; ReactX traces through REACTX_LOG instead */
EXTERN_C
VOID
WINAPI
MFTraceError(
    _In_ HRESULT hr,
    _In_opt_ PCSTR File,
    _In_ DWORD Line,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    RX_TRACE(L"failure 0x%08lX at %S:%lu", hr, File != nullptr ? File : "?", Line);
}

EXTERN_C
VOID
WINAPI
MFTraceFuncEnter(
    _In_opt_ PVOID Context,
    _In_opt_ PCSTR Function,
    _In_ DWORD Line)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Function);
    UNREFERENCED_PARAMETER(Line);
}

/* ReactX keeps no call stack contexts, so there is nothing to hand out or snapshot */
EXTERN_C
PVOID
WINAPI
MFGetCallStackTracingWeakReference(VOID)
{
    return nullptr;
}

EXTERN_C
VOID
WINAPI
MFCallStackTracingClearSnapshot(
    _In_opt_ IMFAsyncResult* Result)
{
    UNREFERENCED_PARAMETER(Result);
}

EXTERN_C
VOID
WINAPI
MFCallStackTracingTakeSnapshot(
    _In_opt_ IMFAsyncResult* Result)
{
    UNREFERENCED_PARAMETER(Result);
}

EXTERN_C
VOID
WINAPI
MFCallStackTracingRestoreSnapshot(
    _In_opt_ IMFAsyncResult* Result)
{
    UNREFERENCED_PARAMETER(Result);
}

EXTERN_C
HRESULT
WINAPI
MFCallStackTracingLogSessionErrors(
    _In_ REFGUID Session,
    _In_ DWORD Flags,
    _In_ DWORD Count,
    _In_opt_ PVOID Errors)
{
    UNREFERENCED_PARAMETER(Session);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Errors);
    return S_OK;
}
