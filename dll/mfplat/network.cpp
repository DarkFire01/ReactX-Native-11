/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The socket helpers of the network sources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <winsock2.h>
#include <ws2tcpip.h>

#include "mfplat.hpp"

/* Fills in the any address of a family, which only needs the platform started */
EXTERN_C
HRESULT
WINAPI
MFSetSockaddrAny(
    _In_ USHORT Family,
    _Out_ SOCKADDR_STORAGE* Address)
{
    SOCKADDR_IN* Inet;

    if (!MpIsStarted())
        return MF_E_PLATFORM_NOT_INITIALIZED;

    if (Family == AF_INET)
    {
        /* The padding of sockaddr_in is left as the caller had it */
        Inet = reinterpret_cast<SOCKADDR_IN*>(Address);
        Inet->sin_family = AF_INET;
        Inet->sin_port = 0;
        Inet->sin_addr.s_addr = INADDR_ANY;
        return S_OK;
    }

    if (Family == AF_INET6)
    {
        ZeroMemory(Address, sizeof(SOCKADDR_IN6));
        Address->ss_family = AF_INET6;
        return S_OK;
    }

    return HRESULT_FROM_WIN32(WSAEAFNOSUPPORT);
}

/* S_OK when both name the same host, S_FALSE otherwise; ports do not count */
EXTERN_C
HRESULT
WINAPI
MFCompareSockaddrAddresses(
    _In_opt_ const SOCKADDR_STORAGE* Left,
    _In_opt_ const SOCKADDR_STORAGE* Right)
{
    const SOCKADDR_IN6* Left6;
    const SOCKADDR_IN6* Right6;

    if (!MpIsStarted())
        return MF_E_PLATFORM_NOT_INITIALIZED;
    if (Left == nullptr || Right == nullptr || Left->ss_family != Right->ss_family)
        return S_FALSE;

    if (Left->ss_family == AF_INET)
    {
        return reinterpret_cast<const SOCKADDR_IN*>(Left)->sin_addr.s_addr ==
               reinterpret_cast<const SOCKADDR_IN*>(Right)->sin_addr.s_addr ? S_OK : S_FALSE;
    }

    if (Left->ss_family == AF_INET6)
    {
        Left6 = reinterpret_cast<const SOCKADDR_IN6*>(Left);
        Right6 = reinterpret_cast<const SOCKADDR_IN6*>(Right);
        return memcmp(&Left6->sin6_addr, &Right6->sin6_addr, sizeof(Left6->sin6_addr)) == 0 ? S_OK : S_FALSE;
    }

    return S_FALSE;
}

/*
 * The rest belongs to the network source stack, which ReactX does not carry.
 * Each answers as Windows does before the platform starts and fails after.
 */
static
HRESULT
MpNetworkUnavailable(VOID)
{
    if (!MpIsStarted())
        return MF_E_PLATFORM_NOT_INITIALIZED;
    return E_NOTIMPL;
}

EXTERN_C
HRESULT
WINAPI
MFGetNumericNameFromSockaddr(
    _In_ const SOCKADDR* Address,
    _In_ int AddressLength,
    _Out_writes_opt_(*NameLength) PWSTR Name,
    _Inout_opt_ DWORD* NameLength)
{
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(AddressLength);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(NameLength);

    RX_UNIMPLEMENTED();
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFGetSockaddrFromNumericName(
    _In_ USHORT Family,
    _In_opt_z_ PCWSTR Name,
    _Out_opt_ SOCKADDR_STORAGE* Address)
{
    UNREFERENCED_PARAMETER(Family);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Address);

    RX_UNIMPLEMENTED();
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFBeginGetHostByName(
    _In_opt_z_ PCWSTR HostName,
    _In_opt_ IMFAsyncCallback* Callback,
    _In_opt_ IUnknown* State)
{
    UNREFERENCED_PARAMETER(HostName);
    UNREFERENCED_PARAMETER(Callback);
    UNREFERENCED_PARAMETER(State);

    RX_UNIMPLEMENTED();
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFEndGetHostByName(
    _In_opt_ IMFAsyncResult* Result,
    _Out_opt_ PVOID Addresses,
    _Out_opt_ DWORD* Count)
{
    UNREFERENCED_PARAMETER(Result);
    UNREFERENCED_PARAMETER(Addresses);
    UNREFERENCED_PARAMETER(Count);

    RX_UNIMPLEMENTED();
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFCreateSocket(
    _In_ int Family,
    _In_opt_ PVOID Reserved,
    _In_ int Protocol,
    _Outptr_opt_ IUnknown** Socket)
{
    UNREFERENCED_PARAMETER(Family);
    UNREFERENCED_PARAMETER(Reserved);
    UNREFERENCED_PARAMETER(Protocol);

    RX_UNIMPLEMENTED();
    if (Socket != nullptr)
        *Socket = nullptr;
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFCreateSocketListener(
    _In_ int Family,
    _In_opt_ PVOID Callback,
    _Outptr_opt_ IUnknown** Listener)
{
    UNREFERENCED_PARAMETER(Family);
    UNREFERENCED_PARAMETER(Callback);

    RX_UNIMPLEMENTED();
    if (Listener != nullptr)
        *Listener = nullptr;
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFCreateUdpSockets(
    _In_opt_ PVOID Address,
    _In_ DWORD Count,
    _In_opt_ PVOID Ports,
    _Outptr_opt_ IUnknown** Sockets)
{
    UNREFERENCED_PARAMETER(Address);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Ports);

    RX_UNIMPLEMENTED();
    if (Sockets != nullptr)
        *Sockets = nullptr;
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFWrapSocket(
    _In_ SOCKET Socket,
    _In_ DWORD Flags,
    _In_opt_ PVOID Reserved,
    _In_ DWORD Protocol)
{
    UNREFERENCED_PARAMETER(Socket);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Reserved);
    UNREFERENCED_PARAMETER(Protocol);

    RX_UNIMPLEMENTED();
    return MpNetworkUnavailable();
}

EXTERN_C
HRESULT
WINAPI
MFGetAdaptersAddresses(
    _In_ ULONG Family,
    _Outptr_opt_ PVOID* Addresses)
{
    UNREFERENCED_PARAMETER(Family);

    RX_UNIMPLEMENTED();
    if (Addresses != nullptr)
        *Addresses = nullptr;
    return MpNetworkUnavailable();
}

/* MFGetAdaptersAddresses hands nothing out, so there is nothing to free */
EXTERN_C
HRESULT
WINAPI
MFFreeAdaptersAddresses(
    _In_opt_ PVOID Addresses)
{
    UNREFERENCED_PARAMETER(Addresses);
    return S_OK;
}
