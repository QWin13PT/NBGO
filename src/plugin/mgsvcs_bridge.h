// Command-list bridge: run our own GPU work (DLAA) at a point inside a deferred context's
// recording, on the immediate context, without reordering the game's commands.
//
// Ported from Nexus 2615 "MGSV DLSS" mod-source/command_bridge.hpp (0BSD, original authors
// "MGSV DLSS research contributors"). ADR-0024.
//
// How it works:
//   Cut()     on the deferred context: FinishCommandList(TRUE) closes everything recorded so far
//             into a "prefix" list and remembers an action to run after it. Recording continues.
//   Finish()  when the game finishes the list: wrap [prefixes + actions + tail] in a fake list.
//   Execute() on the immediate context: run prefix, action, ..., tail, inside a private
//             device-context state so the actions cannot disturb the game's bindings.
#pragma once
#include <d3d11_1.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace mgsvcs_bridge {

typedef HRESULT(STDMETHODCALLTYPE* FinishFn)(ID3D11DeviceContext*, BOOL, ID3D11CommandList**);
typedef void(STDMETHODCALLTYPE* ExecuteFn)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
typedef std::function<void(ID3D11DeviceContext*)> Action;

// {6B0F3E52-8D1A-4C55-9C2B-0D7E4A1F3B61}
static const GUID kBridgeListId = { 0x6b0f3e52, 0x8d1a, 0x4c55, { 0x9c, 0x2b, 0x0d, 0x7e, 0x4a, 0x1f, 0x3b, 0x61 } };
// {2E4C9A17-55B3-4F0E-8A61-C93D7B20E4F8}
static const GUID kContextTagId = { 0x2e4c9a17, 0x55b3, 0x4f0e, { 0x8a, 0x61, 0xc9, 0x3d, 0x7b, 0x20, 0xe4, 0xf8 } };
static const size_t kMaxCutsPerList = 4;

template <class T> struct ReleaseCom
{
    void operator()(T* p) const
    {
        if (p)
        {
            p->Release();
        }
    }
};
template <class T> using Owner = std::unique_ptr<T, ReleaseCom<T>>;

struct Segment
{
    Owner<ID3D11CommandList> prefix;
    Action action;
};

struct PendingState
{
    std::mutex mutex;
    std::map<ID3D11DeviceContext*, std::vector<Segment>> pending;
};

// Attached to each deferred context we cut; drops unfinished prefixes when the context dies.
struct ContextTag final : IUnknown
{
    std::atomic<ULONG> refs{ 1 };
    std::weak_ptr<PendingState> state;
    ID3D11DeviceContext* context;
    ContextTag(std::shared_ptr<PendingState> s, ID3D11DeviceContext* c) : state(s), context(c) {}
    ~ContextTag()
    {
        if (auto s = state.lock())
        {
            std::lock_guard<std::mutex> lock(s->mutex);
            s->pending.erase(context);
        }
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if (iid == __uuidof(IUnknown))
        {
            *out = this;
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG n = --refs;
        if (!n)
        {
            delete this;
        }
        return n;
    }
};

// What the game receives from FinishCommandList when a cut happened. Only our Execute unwraps it.
struct List final : ID3D11CommandList
{
    std::atomic<ULONG> refs{ 1 };
    Owner<ID3D11CommandList> tail;
    std::vector<Segment> segments;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID3D11DeviceChild) ||
            iid == __uuidof(ID3D11CommandList) || iid == kBridgeListId)
        {
            *out = static_cast<ID3D11CommandList*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG n = --refs;
        if (!n)
        {
            delete this;
        }
        return n;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** d) override { tail->GetDevice(d); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, UINT* n, void* p) override { return tail->GetPrivateData(g, n, p); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, UINT n, const void* p) override { return tail->SetPrivateData(g, n, p); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID g, const IUnknown* p) override
    {
        return tail->SetPrivateDataInterface(g, p);
    }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return tail->GetContextFlags(); }
};

class Bridge
{
public:
    // Call on the deferred context's recording thread, right after the draw we want to follow.
    HRESULT Cut(ID3D11DeviceContext* c, FinishFn finish, Action action)
    {
        if (!c || !finish || c->GetType() != D3D11_DEVICE_CONTEXT_DEFERRED)
        {
            return E_INVALIDARG;
        }
        UINT size = sizeof(IUnknown*);
        IUnknown* existing = nullptr;
        if (SUCCEEDED(c->GetPrivateData(kContextTagId, &size, &existing)) && existing)
        {
            existing->Release();
        }
        else
        {
            ContextTag* tag = new (std::nothrow) ContextTag(state_, c);
            if (!tag)
            {
                return E_OUTOFMEMORY;
            }
            HRESULT hr = c->SetPrivateDataInterface(kContextTagId, tag);
            tag->Release();
            if (FAILED(hr))
            {
                return hr;
            }
        }
        std::lock_guard<std::mutex> lock(state_->mutex);
        std::vector<Segment>* entries = nullptr;
        try
        {
            entries = &state_->pending[c];
            if (entries->size() >= kMaxCutsPerList)
            {
                return E_BOUNDS;
            }
            entries->reserve(entries->size() + 1);  // no allocation after the native Finish
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        ID3D11CommandList* prefix = nullptr;
        HRESULT hr = finish(c, TRUE, &prefix);  // TRUE: deferred state survives for the tail
        if (SUCCEEDED(hr))
        {
            entries->push_back({ Owner<ID3D11CommandList>(prefix), std::move(action) });
        }
        return hr;
    }

    HRESULT Finish(ID3D11DeviceContext* c, BOOL restore, ID3D11CommandList** out, FinishFn finish)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        auto it = state_->pending.find(c);
        if (it == state_->pending.end() || it->second.empty())
        {
            return finish(c, restore, out);
        }
        List* wrapper = new (std::nothrow) List;
        if (!wrapper)
        {
            return E_OUTOFMEMORY;
        }
        ID3D11CommandList* tail = nullptr;
        HRESULT hr = finish(c, restore, &tail);
        if (FAILED(hr))
        {
            delete wrapper;
            return hr;
        }
        wrapper->tail.reset(tail);
        wrapper->segments = std::move(it->second);
        state_->pending.erase(it);
        if (out)
        {
            *out = wrapper;
        }
        else
        {
            wrapper->Release();
        }
        return hr;
    }

    // Plain lists pass straight through. Wrapped lists on a non-immediate context (nested execute)
    // run their parts without actions. Returns false when actions were skipped.
    bool Execute(ID3D11DeviceContext* c, ID3D11CommandList* list, BOOL restore, ExecuteFn execute)
    {
        List* raw = nullptr;
        if (!list || FAILED(list->QueryInterface(kBridgeListId, reinterpret_cast<void**>(&raw))))
        {
            execute(c, list, restore);
            return true;
        }
        Owner<List> wrapped(raw);
        Owner<ID3D11Device1> d1;
        Owner<ID3D11DeviceContext1> c1;
        if (c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
        {
            ID3D11Device* dev = nullptr;
            ID3D11Device1* d1raw = nullptr;
            ID3D11DeviceContext1* c1raw = nullptr;
            c->GetDevice(&dev);
            if (dev)
            {
                dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1raw));
                dev->Release();
            }
            c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1raw));
            d1.reset(d1raw);
            c1.reset(c1raw);
        }
        ID3DDeviceContextState* isolated = d1 && c1 ? IsolatedState(d1.get()) : nullptr;
        if (!isolated)
        {
            for (auto& segment : wrapped->segments)
            {
                execute(c, segment.prefix.get(), TRUE);
            }
            execute(c, wrapped->tail.get(), restore);
            return false;
        }
        ID3DDeviceContextState* previousRaw = nullptr;
        c1->SwapDeviceContextState(isolated, &previousRaw);
        Owner<ID3DDeviceContextState> previous(previousRaw);
        for (auto& segment : wrapped->segments)
        {
            execute(c, segment.prefix.get(), FALSE);
            segment.action(c);
            c->ClearState();
        }
        execute(c, wrapped->tail.get(), FALSE);
        c->ClearState();
        c1->SwapDeviceContextState(previous.get(), nullptr);
        if (!restore)
        {
            c->ClearState();
        }
        return true;
    }

private:
    // One private state object per device, created once on the immediate (render) thread.
    ID3DDeviceContextState* IsolatedState(ID3D11Device1* d1)
    {
        std::lock_guard<std::mutex> lock(isolatedMutex_);
        if (isolated_ && isolatedDevice_ == d1)
        {
            return isolated_.get();
        }
        D3D_FEATURE_LEVEL level = d1->GetFeatureLevel();
        ID3DDeviceContextState* raw = nullptr;
        if (FAILED(d1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &raw)) ||
            !raw)
        {
            return nullptr;
        }
        isolated_.reset(raw);
        isolatedDevice_ = d1;
        return raw;
    }

    std::shared_ptr<PendingState> state_ = std::make_shared<PendingState>();
    std::mutex isolatedMutex_;
    Owner<ID3DDeviceContextState> isolated_;
    ID3D11Device1* isolatedDevice_ = nullptr;
};

}  // namespace mgsvcs_bridge
