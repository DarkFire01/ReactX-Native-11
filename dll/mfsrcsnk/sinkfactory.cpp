/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Sink class factories that mf.dll creates the archive sinks through
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "mfsrcsnk.hpp"

class SsSinkFactory final : public IRxMfSinkFactory
{
public:
    explicit
    SsSinkFactory(
        _In_ SsContainer Container) : Container(Container)
    {
        SsModuleLock();
    }

    ~SsSinkFactory()
    {
        SsModuleUnlock();
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Riid,
        _COM_Outptr_ void** Object) override
    {
        if (Object == nullptr)
            return E_POINTER;
        if (Riid == __uuidof(IUnknown) || Riid == __uuidof(IRxMfSinkFactory))
        {
            *Object = static_cast<IRxMfSinkFactory*>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&RefCount);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        ULONG Count = InterlockedDecrement(&RefCount);

        if (Count == 0)
            delete this;
        return Count;
    }

    STDMETHODIMP
    CreateMediaSink(
        _In_ IMFByteStream* ByteStream,
        _In_ DWORD StreamCount,
        _In_reads_(StreamCount) IMFMediaType** Types,
        _In_opt_ IMFAttributes* Configuration,
        _COM_Outptr_ IMFMediaSink** Sink) override
    {
        std::vector<IMFMediaType*> Present;
        std::vector<DWORD> Identifiers;
        std::unique_ptr<SsMuxer> Muxer;
        DWORD Index;

        if (Sink == nullptr)
            return E_POINTER;
        *Sink = nullptr;
        if (ByteStream == nullptr || (StreamCount != 0 && Types == nullptr))
            return E_INVALIDARG;

        switch (Container)
        {
            case SsContainer::Mpeg4:
            case SsContainer::FragmentedMpeg4:
            case SsContainer::ThreeGp:
                /* Absent video or audio means no such stream; the others keep their place's identifier */
                for (Index = 0; Index < StreamCount; Index++)
                {
                    if (Types[Index] != nullptr)
                    {
                        Present.push_back(Types[Index]);
                        Identifiers.push_back(Index + 1);
                    }
                }
                if (Present.empty())
                    return E_INVALIDARG;
                Muxer = SsCreateMpeg4Muxer(Container, Configuration);
                break;

            case SsContainer::Wave:
                if (StreamCount != 1 || Types[0] == nullptr)
                    return E_INVALIDARG;
                Present.push_back(Types[0]);
                Identifiers.push_back(1);
                Muxer = SsCreateWaveMuxer();
                break;

            case SsContainer::Mp3:
            case SsContainer::Adts:
                /* One audio stream, whose type may come later */
                if (StreamCount != 1)
                    return E_INVALIDARG;
                Present.push_back(Types[0]);
                Identifiers.push_back(1);
                Muxer = SsCreateRawMuxer(Container);
                break;

            default:
                RX_UNIMPLEMENTED();
                return E_NOTIMPL;
        }

        if (!Muxer)
            return E_OUTOFMEMORY;
        return SsCreateMediaSink(ByteStream, (DWORD)Present.size(), Present.data(), Identifiers.data(), Muxer, Sink);
    }

private:
    LONG RefCount = 1;
    SsContainer Container;
};

HRESULT
SsCreateSinkFactory(
    _In_ SsContainer Container,
    _In_ REFIID Riid,
    _COM_Outptr_ void** Object)
{
    SsSinkFactory* Factory;
    HRESULT hr;

    *Object = nullptr;
    Factory = new (std::nothrow) SsSinkFactory(Container);
    if (Factory == nullptr)
        return E_OUTOFMEMORY;
    hr = Factory->QueryInterface(Riid, Object);
    Factory->Release();
    return hr;
}
