#include "TextService.h"
#include "Guids.h"
#include "ModuleState.h"
#include <InputScope.h>
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>
namespace ChiaKey::WindowsTsf {
HMODULE g_module = nullptr;
std::atomic<long> g_objectCount{0}, g_serverLocks{0};
namespace {
using Microsoft::WRL::ComPtr;
void Check(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
    std::cout << "PASS: " << message << '\n';
}
// SetKeyboardState changes only this test thread's key-state table; no input
// events are sent to other applications. Restore it even when a check throws.
class KeyboardState final {
    std::array<BYTE, 256> saved_{};
    std::array<BYTE, 256> state_{};
public:
    KeyboardState() {
        if (!GetKeyboardState(saved_.data()) || !SetKeyboardState(state_.data()))
            throw std::runtime_error("could not initialize test keyboard state");
    }
    ~KeyboardState() { SetKeyboardState(saved_.data()); }
    void setDown(UINT key, bool down) {
        state_.at(key) = down ? 0x80 : 0;
        if (!SetKeyboardState(state_.data()))
            throw std::runtime_error("could not set test keyboard state");
    }
};
// Only stands for a position; the input-scope double ignores it.
class Range final : public ITfRange {
    ULONG refs_ = 1;
public:
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfRange) *p = static_cast<ITfRange*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP GetText(TfEditCookie, DWORD, WCHAR*, ULONG, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP SetText(TfEditCookie, DWORD, const WCHAR*, LONG) override { return E_NOTIMPL; }
    STDMETHODIMP GetFormattedText(TfEditCookie, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(TfEditCookie, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP InsertEmbedded(TfEditCookie, DWORD, IDataObject*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStart(TfEditCookie, LONG, LONG*, const TF_HALTCOND*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEnd(TfEditCookie, LONG, LONG*, const TF_HALTCOND*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEmpty(TfEditCookie, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP Collapse(TfEditCookie, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualStart(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualEnd(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareStart(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareEnd(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP AdjustForInsert(TfEditCookie, ULONG, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetGravity(TfGravity*, TfGravity*) override { return E_NOTIMPL; }
    STDMETHODIMP SetGravity(TfEditCookie, TfGravity, TfGravity) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }
};
class InputScopes final : public ITfReadOnlyProperty, public ITfInputScope {
    ULONG refs_ = 1;
    std::vector<InputScope> scopes_;
public:
    explicit InputScopes(std::vector<InputScope> scopes) : scopes_(std::move(scopes)) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfReadOnlyProperty) *p = static_cast<ITfReadOnlyProperty*>(this);
        else if (iid == __uuidof(ITfInputScope)) *p = static_cast<ITfInputScope*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP GetType(GUID*) override { return E_NOTIMPL; }
    STDMETHODIMP EnumRanges(TfEditCookie, IEnumTfRanges**, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(TfEditCookie, ITfRange*, VARIANT* value) override {
        value->vt = VT_UNKNOWN;
        value->punkVal = static_cast<ITfInputScope*>(this);
        AddRef(); return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext**) override { return E_NOTIMPL; }
    STDMETHODIMP GetInputScopes(InputScope** scopes, UINT* count) override {
        *count = static_cast<UINT>(scopes_.size());
        *scopes = static_cast<InputScope*>(CoTaskMemAlloc(sizeof(InputScope) * scopes_.size()));
        if (!*scopes) return E_OUTOFMEMORY;
        std::copy(scopes_.begin(), scopes_.end(), *scopes);
        return S_OK;
    }
    STDMETHODIMP GetPhrase(BSTR**, UINT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetRegularExpression(BSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSRGS(BSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP GetXML(BSTR*) override { return E_NOTIMPL; }
};
class Context final : public ITfContext, public ITfSource {
    ULONG refs_ = 1;
public:
    unsigned requests = 0;
    enum class KeyScheduling { ReadOnly, Queued, Inline, Rejected };
    KeyScheduling keyScheduling = KeyScheduling::ReadOnly;
    ComPtr<ITfEditSession> queued;
    unsigned advised = 0;
    ComPtr<InputScopes> inputScopes;
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfContext) *p = static_cast<ITfContext*>(this);
        else if (iid == IID_ITfSource) *p = static_cast<ITfSource*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP RequestEditSession(TfClientId, ITfEditSession* session, DWORD flags,
                                    HRESULT* result) override {
        ++requests;
        if (!(flags & TF_ES_READWRITE & ~TF_ES_READ)) { *result = session->DoEditSession(1); return S_OK; }
        if (keyScheduling == KeyScheduling::ReadOnly) { *result = TF_E_READONLY; return S_OK; }
        if (flags & TF_ES_SYNC) { *result = TF_E_SYNCHRONOUS; return S_OK; }
        const auto scheduling = keyScheduling;
        keyScheduling = KeyScheduling::ReadOnly;
        if (scheduling == KeyScheduling::Rejected) { *result = E_FAIL; return E_FAIL; }
        if (scheduling == KeyScheduling::Inline) { *result = session->DoEditSession(1); return S_OK; }
        queued = session;
        *result = TF_S_ASYNC;
        return S_OK;
    }
    STDMETHODIMP InWriteSession(TfClientId, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG, TF_SELECTION*, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION*) override { return E_NOTIMPL; }
    STDMETHODIMP GetStart(TfEditCookie, ITfRange** range) override { *range = new Range; return S_OK; }
    STDMETHODIMP GetEnd(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetActiveView(ITfContextView**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumViews(IEnumTfContextViews**) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS*) override { return E_NOTIMPL; }
    STDMETHODIMP GetProperty(REFGUID, ITfProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP GetAppProperty(REFGUID, ITfReadOnlyProperty** property) override {
        *property = nullptr;
        return inputScopes ? inputScopes->QueryInterface(IID_PPV_ARGS(property)) : S_FALSE;
    }
    STDMETHODIMP TrackProperties(const GUID**, ULONG, const GUID**, ULONG, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumProperties(IEnumTfProperties**) override { return E_NOTIMPL; }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange*, ITfRangeBackup**) override { return E_NOTIMPL; }
    STDMETHODIMP AdviseSink(REFIID, IUnknown*, DWORD* cookie) override { ++advised; *cookie = 1; return S_OK; }
    STDMETHODIMP UnadviseSink(DWORD) override { return S_OK; }
};
class Document final : public ITfDocumentMgr {
    ULONG refs_ = 1;
public:
    ComPtr<ITfContext> context;
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfDocumentMgr) *p = static_cast<ITfDocumentMgr*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP CreateContext(TfClientId, DWORD, IUnknown*, ITfContext**, TfEditCookie*) override { return E_NOTIMPL; }
    STDMETHODIMP Push(ITfContext*) override { return E_NOTIMPL; }
    STDMETHODIMP Pop(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP GetTop(ITfContext** p) override { return context.CopyTo(p); }
    STDMETHODIMP GetBase(ITfContext** p) override { return context.CopyTo(p); }
    STDMETHODIMP EnumContexts(IEnumTfContexts**) override { return E_NOTIMPL; }
};
class Manager final : public ITfThreadMgr {
    ULONG refs_ = 1;
public:
    ComPtr<ITfDocumentMgr> focused;
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfThreadMgr) *p = static_cast<ITfThreadMgr*>(this);
        else if (iid == IID_ITfCompartmentMgr && local)
            return local.CopyTo(reinterpret_cast<ITfCompartmentMgr**>(p));
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP Activate(TfClientId*) override { return E_NOTIMPL; }
    STDMETHODIMP Deactivate() override { return E_NOTIMPL; }
    STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs**) override { return E_NOTIMPL; }
    STDMETHODIMP GetFocus(ITfDocumentMgr** p) override { return focused.CopyTo(p); }
    STDMETHODIMP SetFocus(ITfDocumentMgr*) override { return E_NOTIMPL; }
    STDMETHODIMP AssociateFocus(HWND, ITfDocumentMgr*, ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP IsThreadFocus(BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetFunctionProvider(REFCLSID, ITfFunctionProvider**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders**) override { return E_NOTIMPL; }
    ComPtr<ITfCompartmentMgr> global;
    ComPtr<ITfCompartmentMgr> local;  // the thread's own compartments, such as open/close
    STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr** p) override {
        return global ? global.CopyTo(p) : E_NOTIMPL;
    }
};
// one compartment: the desktop-wide one every app's TSF thread sees, or a thread's own
class FakeCompartments final : public ITfCompartmentMgr, public ITfCompartment {
    ULONG refs_ = 1;
    GUID guid_;
public:
    explicit FakeCompartments(REFGUID guid) : guid_(guid) {}
    LONG value = 0;
    bool hasValue = false;
    unsigned writes = 0;
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfCompartmentMgr) *p = static_cast<ITfCompartmentMgr*>(this);
        else if (iid == IID_ITfCompartment) *p = static_cast<ITfCompartment*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP GetCompartment(REFGUID guid, ITfCompartment** p) override {
        if (guid != guid_) return E_INVALIDARG;
        *p = static_cast<ITfCompartment*>(this); AddRef(); return S_OK;
    }
    STDMETHODIMP ClearCompartment(TfClientId, REFGUID) override { return E_NOTIMPL; }
    STDMETHODIMP EnumCompartments(IEnumGUID**) override { return E_NOTIMPL; }
    STDMETHODIMP SetValue(TfClientId, const VARIANT* v) override {
        if (v->vt != VT_I4) return E_INVALIDARG;
        value = v->lVal; hasValue = true; ++writes; return S_OK;
    }
    STDMETHODIMP GetValue(VARIANT* v) override {
        VariantInit(v);
        if (hasValue) { v->vt = VT_I4; v->lVal = value; }
        return hasValue ? S_OK : S_FALSE;
    }
};
class Composition final : public ITfComposition {
    ULONG refs_ = 1;
public:
    
    STDMETHODIMP QueryInterface(REFIID iid, void** p) override {
        *p = nullptr;
        if (iid == IID_IUnknown || iid == IID_ITfComposition) *p = static_cast<ITfComposition*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = --refs_; if (!n) delete this; return n; }
    STDMETHODIMP GetRange(ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStart(TfEditCookie, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEnd(TfEditCookie, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP EndComposition(TfEditCookie) override { return S_OK; }
};
}
// Exercise production sinks with COM host doubles, without registration,
// windows, lexicon, user settings, or loading a test DLL into Office.
struct TextServiceFocusTest {
    static void Run() {
        KeyboardState keyboard;
        ComPtr<Context> oldContext, composing, other;
        oldContext.Attach(new Context); composing.Attach(new Context); other.Attach(new Context);
        ComPtr<Document> active, different;
        active.Attach(new Document); active->context = composing;
        different.Attach(new Document); different->context = other;
        ComPtr<Manager> manager; manager.Attach(new Manager);
        ComPtr<TextService> service; service.Attach(new TextService);
        service->threadManager_ = manager; service->clientId_ = 1;
        auto seed = [&] {
            service->composition_.Attach(new Composition);
            service->compositionContext_ = composing;
            service->adviseTextEditSink(oldContext.Get());
            manager->focused = active;
        };
        seed();
        service->OnSetFocus(active.Get(), nullptr);
        Check(composing->requests == 0 && service->composition_,
              "composition context survives focus restoration even when the old sink differs");
        Check(service->textEditContext_.Get() == composing.Get(), "sink reconnects to restored context");
        seed();
        service->keyEditDepth_ = 2;
        service->OnSetFocus(nullptr, active.Get());
        service->OnSetFocus(active.Get(), nullptr);
        service->finishKeyEdit();
        Check(service->deferredDocumentFocus_ && composing->requests == 0,
              "nested edit does not replay transient null focus");
        service->finishKeyEdit();
        Check(!service->deferredDocumentFocus_ && service->composition_ && composing->requests == 0,
              "queued edit reconciles restored focus without committing");
        seed();
        service->keyEditDepth_ = 1; service->pressedVirtualKeys_.insert('S');
        keyboard.setDown('S', true);
        service->OnSetFocus(nullptr, active.Get());
        service->OnSetFocus(active.Get(), nullptr);
        service->finishKeyEdit();
        Check(service->deferredDocumentFocus_, "defer focus until the physical key release");
        BOOL eaten = TRUE;
        keyboard.setDown('S', false);
        service->OnTestKeyUp(composing.Get(), 'S', 0, &eaten);
        Check(!eaten && !service->deferredDocumentFocus_ && service->composition_ && composing->requests == 0,
              "unclaimed key-up test still reconciles final focus");
        seed();
        service->keyEditDepth_ = 1;
        service->OnSetFocus(different.Get(), active.Get()); manager->focused = different;
        service->finishKeyEdit();
        Check(composing->requests == 1, "genuine document switch still requests commit");
        Check(service->textEditContext_.Get() == other.Get(), "genuine switch reconnects sink");
        seed();
        service->keyEditDepth_ = 1;
        service->OnSetFocus(nullptr, active.Get()); manager->focused.Reset();
        service->finishKeyEdit();
        Check(composing->requests == 2 && !service->textEditContext_,
              "genuine loss of focus still commits and disconnects sink");
        seed();
        service->keyEditDepth_ = 1;
        service->pressedVirtualKeys_.insert('S');
        keyboard.setDown('S', true);
        service->pressedVirtualKeys_.insert('U');
        keyboard.setDown('U', true);
        service->OnSetFocus(nullptr, active.Get());
        service->finishKeyEdit();
        keyboard.setDown('U', false);
        service->OnTestKeyUp(composing.Get(), 'U', 0, &eaten);
        service->OnKeyUp(composing.Get(), 'U', 0, &eaten);
        Check(service->deferredDocumentFocus_ && service->pressedVirtualKeys_.count('S') &&
                  composing->requests == 2,
              "releasing one overlapping key does not reconcile transient focus");
        keyboard.setDown('S', false);
        service->OnTestKeyUp(composing.Get(), 'S', 0, &eaten);
        Check(!service->deferredDocumentFocus_ && service->pressedVirtualKeys_.empty() &&
                  composing->requests == 2,
              "only the final overlapping key release reconciles restored focus");

        seed();
        service->keyEditDepth_ = 1;
        service->pressedVirtualKeys_.insert('S');
        keyboard.setDown('S', true);
        manager->focused = different;
        service->OnSetFocus(different.Get(), active.Get());
        service->finishKeyEdit();
        service->OnKillThreadFocus();
        Check(service->pressedVirtualKeys_.empty() && !service->deferredDocumentFocus_ &&
                  service->textEditContext_.Get() == other.Get() && composing->requests == 3,
              "leaving the thread clears keys whose release goes to another app");

        seed();
        const unsigned lostReleaseRequests = composing->requests;
        service->keyEditDepth_ = 1;
        service->pressedVirtualKeys_.insert('S');
        service->pressedVirtualKeys_.insert('U');
        keyboard.setDown('S', true);
        keyboard.setDown('U', false); // key-up was consumed by another host window
        manager->focused = different;
        service->OnSetFocus(different.Get(), active.Get());
        Check(service->pressedVirtualKeys_.size() == 1 && service->pressedVirtualKeys_.count('S') &&
                  service->deferredDocumentFocus_ && composing->requests == lostReleaseRequests,
              "focus callback prunes released keys while preserving held overlapping keys");
        // No OnTestKeyUp or OnKeyUp is delivered for the final key either.
        keyboard.setDown('S', false);
        service->finishKeyEdit();
        Check(service->pressedVirtualKeys_.empty() && !service->deferredDocumentFocus_ &&
                  composing->requests == lostReleaseRequests + 1 &&
                  service->textEditContext_.Get() == other.Get(),
              "edit completion reconciles a document switch despite missing key-up callbacks");

        // Reject candidate selection before engine/settings access so the actual
        // production edit session can run against these minimal context doubles.
        KeyEvent event;
        event.candidateIndex = 0;
        seed();
        composing->keyScheduling = Context::KeyScheduling::Queued;
        service->pressedVirtualKeys_.insert('S');
        keyboard.setDown('S', true);
        service->runKeySession(composing.Get(), event, &eaten);
        Check(eaten && composing->queued && service->pendingKeyFocusSessions_ == 1,
              "TF_S_ASYNC keeps the key session tracked after the request returns");
        auto firstQueued = std::move(composing->queued);
        composing->keyScheduling = Context::KeyScheduling::Queued;
        service->runKeySession(composing.Get(), event, &eaten);
        Check(service->pendingKeyFocusSessions_ == 2, "each queued key session retains focus deferral");
        const unsigned queuedRequests = composing->requests;
        const unsigned previousAdvises = other->advised;
        manager->focused = different;
        service->OnSetFocus(different.Get(), active.Get());
        keyboard.setDown('S', false);
        service->OnTestKeyUp(composing.Get(), 'S', 0, &eaten);
        Check(service->deferredDocumentFocus_ && composing->requests == queuedRequests &&
                  other->advised == previousAdvises,
              "key-up and document switch cannot commit ahead of a queued key session");
        firstQueued->DoEditSession(1);
        Check(service->pendingKeyFocusSessions_ == 1 && service->deferredDocumentFocus_ &&
                  composing->requests == queuedRequests && other->advised == previousAdvises,
              "focus stays deferred until every queued key session has executed");
        firstQueued.Reset();
        auto queued = std::move(composing->queued);
        queued->DoEditSession(1);
        Check(service->pendingKeyFocusSessions_ == 0 && !service->deferredDocumentFocus_ &&
                  composing->requests == queuedRequests + 1 &&
                  service->textEditContext_.Get() == other.Get(),
              "commit and sink reconnection follow queued key execution");
        queued.Reset();

        for (auto scheduling : {Context::KeyScheduling::Inline, Context::KeyScheduling::Rejected}) {
            seed();
            composing->keyScheduling = scheduling;
            service->runKeySession(composing.Get(), event, &eaten);
            Check(service->pendingKeyFocusSessions_ == 0,
                  "inline async retry and rejected scheduling leave no pending focus session");
        }
        seed();
        composing->keyScheduling = Context::KeyScheduling::Queued;
        service->runKeySession(composing.Get(), event, &eaten);
        const unsigned droppedRequests = composing->requests;
        manager->focused = different;
        service->OnSetFocus(different.Get(), active.Get());
        composing->queued.Reset();
        Check(service->pendingKeyFocusSessions_ == 0 && !service->deferredDocumentFocus_ &&
                  composing->requests == droppedRequests + 1,
              "dropping a queued key session releases focus deferral");
        service->composition_.Reset(); service->compositionContext_.Reset();
        service->threadManager_.Reset();
    }

    static void RunRawTextField() {
        ComPtr<Context> context; context.Attach(new Context);
        ComPtr<TextService> service; service.Attach(new TextService);
        service->clientId_ = 1;
        KeyEvent digit;
        digit.virtualKey = '3';
        digit.text = L"3";
        const auto taken = [&](std::vector<InputScope> scopes) {
            context->inputScopes.Attach(new InputScopes(std::move(scopes)));
            return service->rawTextFieldTakesKey(context.Get(), digit);
        };
        Check(!service->rawTextFieldTakesKey(context.Get(), digit),
              "a field that declares no input scope still types Bopomofo");
        Check(!taken({IS_DEFAULT}) && !taken({IS_SEARCH}) && !taken({IS_PRIVATE}),
              "text, search and private fields still type Bopomofo");
        Check(!taken({IS_URL}), "a URL scope still types Bopomofo, as Firefox's address bar has it");
        Check(taken({IS_EMAIL_SMTPEMAILADDRESS}) && taken({IS_EMAIL_USERNAME}),
              "email fields get the key as typed");
        Check(taken({IS_DIGITS}) && taken({IS_NUMBER}) && taken({IS_TELEPHONE_FULLTELEPHONENUMBER}) &&
                  taken({IS_PRIVATE, IS_DIGITS}),
              "number and telephone fields get the key as typed, in private windows too");

        const unsigned requests = context->requests;
        KeyEvent chord = digit;
        chord.control = true;
        Check(!service->rawTextFieldTakesKey(context.Get(), chord),
              "a Ctrl chord in a number field keeps its meaning");
        service->fullWidthMode_ = true;
        Check(!service->rawTextFieldTakesKey(context.Get(), digit),
              "full-width mode still types full-width digits in a number field");
        service->fullWidthMode_ = false;
        service->composition_.Attach(new Composition);
        Check(!service->rawTextFieldTakesKey(context.Get(), digit) && context->requests == requests,
              "a composition in progress keeps its keys");
        service->composition_.Reset();
    }
    // two apps' TSF threads sharing one desktop-wide compartment
    static void RunSharedInputMode() {
        ComPtr<FakeCompartments> global;
        global.Attach(new FakeCompartments(kSharedInputModeCompartmentGuid));
        ComPtr<Manager> firstManager, secondManager;
        firstManager.Attach(new Manager); secondManager.Attach(new Manager);
        firstManager->global = global; secondManager->global = global;
        ComPtr<TextService> first, second;
        first.Attach(new TextService); second.Attach(new TextService);
        first->threadManager_ = firstManager; first->clientId_ = 1;
        second->threadManager_ = secondManager; second->clientId_ = 1;

        const auto sharedMode = [&] { return global->value & 3; };
        Check(first->startupChineseMode(InitialInputMode::LastUsed) &&
                  !first->startupChineseMode(InitialInputMode::English) &&
                  first->startupChineseMode(InitialInputMode::Chinese),
              "an unset shared mode starts in Chinese; the English setting starts in English");
        first->toggleChineseMode();
        Check(!first->chineseMode_ && sharedMode() == 2 && global->writes == 1,
              "the user's switch publishes the shared mode");
        Check(!second->startupChineseMode(InitialInputMode::LastUsed) &&
                  second->startupChineseMode(InitialInputMode::Chinese),
              "a newly opened app starts in the last mode only when that is chosen");
        second->sharedInputModeSeen_ = -1;  // as if second opened before first's switch
        second->followSharedInputMode(InitialInputMode::Chinese);
        Check(second->chineseMode_, "each app keeps its own mode unless the last mode is chosen");
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!second->chineseMode_ && global->writes == 1,
              "focusing another app follows the shared mode without publishing it again");

        first->toggleChineseMode();
        Check(first->chineseMode_ && sharedMode() == 1, "switching back publishes Chinese");
        second->composition_.Attach(new Composition);
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!second->chineseMode_, "an app with a composition keeps its mode until the user switches");
        second->composition_.Reset();
        second->secureMode_ = true;
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!second->chineseMode_, "the secure desktop ignores the shared mode");
        second->toggleChineseMode();
        Check(second->chineseMode_ && global->writes == 2, "the secure desktop does not publish");
        second->secureMode_ = false;
        second->setChineseMode(false, false);
        Check(!second->chineseMode_ && sharedMode() == 1 && global->writes == 2,
              "restoring a thread's own mode does not publish it");

        // another app switched to English while this one holds a composition it cannot commit
        global->value = (((global->value >> 2) + 1) << 2) | 2;
        first->composition_.Attach(new Composition);
        first->toggleChineseMode();
        Check(first->chineseMode_ && sharedMode() == 2 && global->writes == 2,
              "a switch refused for a composition keeps the shared mode");
        first->composition_.Reset();

        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!second->chineseMode_, "the other app's English switch is followed");
        // the taskbar indicator, or an app closing or opening its input method itself
        ComPtr<FakeCompartments> openClose;
        openClose.Attach(new FakeCompartments(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE));
        secondManager->local = openClose;
        openClose->value = 1; openClose->hasValue = true;
        second->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        Check(second->chineseMode_ && sharedMode() == 2 && global->writes == 2,
              "a switch made outside the text service stays in its app");
        second->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        Check(second->chineseMode_ && global->writes == 2,
              "the text service's own open/close writes change nothing");
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(second->chineseMode_, "focusing the app again keeps the mode set from outside");
        first->toggleChineseMode();
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!first->chineseMode_ && !second->chineseMode_ && global->writes == 3,
              "a later switch in another app is still followed");
        openClose->value = 1;
        second->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        first->toggleChineseMode();
        first->toggleChineseMode();
        second->followSharedInputMode(InitialInputMode::LastUsed);
        Check(!first->chineseMode_ && !second->chineseMode_ && global->writes == 5,
              "switching back and forth is followed even when the mode ends where it was");

        // an outside close whose composition commit is queued and then fails
        ComPtr<Context> composing; composing.Attach(new Context);
        const auto closeFromOutside = [&] {
            second->setChineseMode(true, false);
            composing->keyScheduling = Context::KeyScheduling::Queued;
            second->composition_.Attach(new Composition);
            second->compositionContext_ = composing;
            openClose->value = 0;
            second->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        };
        closeFromOutside();
        Check(!second->chineseMode_ && second->pendingModeCommit_ &&
                  !second->pendingModeCommitNotify_,
              "an outside close keeps its quiet policy while the commit is queued");
        composing->queued->DoEditSession(1);
        composing->queued.Reset();
        Check(second->chineseMode_ && !second->pendingModeCommit_ &&
                  second->pendingModeCommitNotify_,
              "a failed queued commit falls back to Chinese and clears its policy");
        closeFromOutside();
        second->toggleChineseMode();
        second->toggleChineseMode();
        Check(!second->chineseMode_ && second->pendingModeCommitNotify_,
              "the user's own switch joining the pending commit keeps its announcement");
        composing->queued->DoEditSession(1);
        composing->queued.Reset();
        // a commit already queued by a focus change, then the app closes its input method
        second->setChineseMode(true, false);
        composing->keyScheduling = Context::KeyScheduling::Queued;
        second->composition_.Attach(new Composition);
        Check(second->requestCommitComposition() && second->pendingModeCommit_,
              "a focus change queues its own commit");
        openClose->value = 0;
        second->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        Check(!second->chineseMode_ && !second->pendingModeCommitNotify_,
              "an outside close joining a queued commit stays quiet");
        composing->queued->DoEditSession(1);
        composing->queued.Reset();
        second->composition_.Reset(); second->compositionContext_.Reset();
        secondManager->local.Reset();

        // an activation that could not read the settings started in Chinese
        first->setChineseMode(true, false);
        first->startupModePending_ = true;
        const unsigned writes = global->writes;
        first->applyPendingStartupMode(InitialInputMode::English);
        Check(!first->chineseMode_ && !first->startupModePending_ && global->writes == writes,
              "an engine that opens late still starts in English when that is chosen");
        first->setChineseMode(true, false);
        first->applyPendingStartupMode(InitialInputMode::English);
        Check(first->chineseMode_, "the start mode is applied once");
        global->value = (((global->value >> 2) + 1) << 2) | 2;
        first->startupModePending_ = true;
        first->applyPendingStartupMode(InitialInputMode::LastUsed);
        Check(!first->chineseMode_ && first->sharedInputModeSeen_ == global->value,
              "an engine that opens late starts in the last mode when that is chosen");
        first->startupModePending_ = true;
        first->toggleChineseMode();
        first->applyPendingStartupMode(InitialInputMode::English);
        Check(first->chineseMode_, "a switch made before the engine opens is kept");

        // a reload that fell back to a backend without an engine asks again until it has one
        first->reloadStateRestored_ = false;
        first->startupModePending_ = true;
        Check(first->RestoreReloadState(kReloadFullWidth) == E_FAIL && !first->chineseMode_ &&
                  first->fullWidthMode_ && !first->startupModePending_,
              "the modes from before a reload come back without waiting for the engine");
        first->toggleChineseMode();
        first->setFullWidthMode(false);
        Check(first->RestoreReloadState(kReloadFullWidth) == E_FAIL && first->chineseMode_ &&
                  !first->fullWidthMode_,
              "asking again keeps the modes chosen since");

        first->setChineseMode(true, false);
        firstManager->global.Reset();
        first->toggleChineseMode();
        Check(!first->chineseMode_ && first->startupChineseMode(InitialInputMode::LastUsed),
              "hosts without a global compartment fall back to per-app modes");
        first->threadManager_.Reset(); second->threadManager_.Reset();
    }

    static void RunCandidateClick() {
        CandidateWindow window;
        size_t picked = 0;
        const auto click = [&](LONG x, LONG y) {
            picked = static_cast<size_t>(-1);
            SendMessageW(window.window_, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
            return picked;
        };
        const auto show = [&](const EngineResult& result) {
            window.show(nullptr, RECT{100, 100, 110, 120}, result);
            window.setSelectionCallback([&](size_t index) { picked = index; });
        };
        EngineResult result;
        result.candidatesVisible = true;
        result.candidates = {{L"1", L"a"}, {L"2", L"b"}, {L"3", L"c"}};
        result.candidatesPerPage = 9;
        result.candidatePage = 2;
        result.candidatePageCount = 2;
        show(result);
        const auto row = [&](int index) {
            return window.scale(20) + window.rowHeight_ * index + window.rowHeight_ / 2;
        };
        const LONG x = window.scale(12);
        Check(click(x, row(0)) == 9 && click(x, row(2)) == 11,
              "clicking a row of the vertical list picks that candidate on its page");
        Check(click(x, window.scale(4)) == static_cast<size_t>(-1) &&
                  click(x, row(3)) == static_cast<size_t>(-1),
              "clicking outside the vertical list's rows picks nothing");

        result.horizontalCandidates = true;
        show(result);
        Check(window.candidateRects_.size() == 3, "the horizontal list has a rect per candidate");
        const RECT cell = window.candidateRects_[1];
        Check(click((cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2) == 10,
              "clicking the horizontal list picks that candidate on its page");
        window.hide();
    }
};
}
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 0;
    try {
        ChiaKey::WindowsTsf::TextServiceFocusTest::Run();
        ChiaKey::WindowsTsf::TextServiceFocusTest::RunRawTextField();
        ChiaKey::WindowsTsf::TextServiceFocusTest::RunSharedInputMode();
        ChiaKey::WindowsTsf::TextServiceFocusTest::RunCandidateClick();
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; result = 1; }
    CoUninitialize(); return result;
}


