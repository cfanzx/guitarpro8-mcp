// ---------------------------------------------------------- M3a document state
static bool readQtProperty(QObject *obj, const char *name, QVariant &out)
{
    if (!obj) return false;
    const QMetaObject *mo = obj->metaObject();
    if (!mo) return false;
    int pi = mo->indexOfProperty(name);
    if (pi < 0) return false;
    QMetaProperty p = mo->property(pi);
    out = p.read(obj);
    return out.isValid();
}

static QByteArray qstringBytes(const QVariant &v)
{
    return v.toString().toUtf8();
}

static void appendDocumentDirty(std::string &o, const ChainInfo &ci, bool compact = false)
{
    QVariant v;
    bool ok = readQtProperty(reinterpret_cast<QObject *>(ci.idoc), "isDirty", v);
    bool dirty = ok && v.toBool();
    if (!ok) {
        unsigned char b = 0;
        ok = safeCopy(&b, (const void *)(ci.data + 0x0a), 1);
        dirty = ok && b != 0;
    }
    o += ",\"isDirty\":" + jsonBool(dirty);
    if (!compact || !ok) o += ",\"isDirtyOk\":" + jsonBool(ok);
}

// A QTabWidget normally owns its stack. GP8 can instead put a separate
// am::gui::TabBar in the main toolbar, outside the central widget.
static bool findDocumentTabControls(const DocumentTab &tab, QPointer<QTabWidget> &owner,
                                    QPointer<QTabBar> &bar)
{
    auto *stack = tab.stack;
    if (!stack || tab.index < 0) return false;
    for (QWidget *p = stack->parentWidget(); p; p = p->parentWidget()) {
        auto *tw = qobject_cast<QTabWidget *>(p);
        if (tw && tw->count() == stack->count() && tw->widget(tab.index) == tab.page) {
            owner = tw;
            return true;
        }
    }
    QWidget *window = stack->window();
    QWidget *parent = stack->parentWidget();
    if (parent) {
        for (auto *tw : parent->findChildren<QTabWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (tw->window() != window || tw->count() != stack->count() ||
                tw->currentIndex() != stack->currentIndex()) continue;
            if (owner) return false;
            owner = tw;
        }
    }
    for (auto *candidate : window->findChildren<QTabBar *>()) {
        if (candidate->window() != window || stack->isAncestorOf(candidate) ||
            candidate->count() != stack->count() || candidate->currentIndex() != stack->currentIndex())
            continue;
        if (candidate->parentWidget() != parent && classNameOf(candidate) != "am::gui::TabBar" &&
            candidate->objectName() != "tabBar") continue;
        if (owner && owner->isAncestorOf(candidate)) continue;
        if (bar || owner) return false;
        bar = candidate;
    }
    return true; // A standalone QStackedWidget can be switched directly.
}

static void appendDocumentPaths(std::string &o, const ChainInfo &ci, const DocumentTab *tab,
                                bool compact)
{
    auto *doc = reinterpret_cast<QObject *>(ci.idoc);
    QVariant opened, save, title;
    bool openedOk = readQtProperty(doc, "openedFilePath", opened);
    bool saveOk = readQtProperty(doc, "saveFilePath", save);
    o += ",\"openedFilePath\":" + jsonStrOrNull(openedOk, toUtf8(opened.toString()));
    if (!compact || !openedOk || !saveOk || opened.toString() != save.toString())
        o += ",\"saveFilePath\":" + jsonStrOrNull(saveOk, toUtf8(save.toString()));
    if (tab) {
        readQtProperty(doc, "title", title);
        std::string name = toUtf8(title.toString());
        if (name.empty()) name = toUtf8(ci.view->windowTitle());
        if (name.empty()) {
            QPointer<QTabWidget> owner;
            QPointer<QTabBar> bar;
            if (findDocumentTabControls(*tab, owner, bar)) {
                if (owner) name = toUtf8(owner->tabText(tab->index));
                else if (bar) name = toUtf8(bar->tabText(tab->index));
            }
        }
        if (name.empty()) {
            name = toUtf8(opened.toString().isEmpty() ? save.toString() : opened.toString());
            size_t sep = name.find_last_of("/\\");
            if (sep != std::string::npos) name.erase(0, sep + 1);
        }
        o += ",\"title\":";
        appendJsonString(o, name);
    }
}

// The caller owns the view search so doc_state can reuse its active-tab lookup.
static std::string documentListJson(std::vector<DocumentTab> &tabs, QWidget *currentView,
                                    bool compact, std::string &error)
{
    std::stable_sort(tabs.begin(), tabs.end(), [](const DocumentTab &a, const DocumentTab &b) {
        return a.index < b.index;
    });
    std::string current, items;
    for (const DocumentTab &tab : tabs) {
        ChainInfo ci;
        if (!resolveViewChain(ci, tab.view)) {
            error = ci.error;
            return {};
        }
        std::string id = ensureDocumentId(ci.view, ci.idoc, ci.score);
        bool selected = tab.view == currentView;
        if (selected) current = id;
        if (!items.empty()) items += ",";
        items += "{\"documentId\":";
        appendJsonString(items, id);
        items += ",\"isCurrent\":" + jsonBool(selected) + ",\"isVisible\":" + jsonBool(tab.visible);
        appendDocumentDirty(items, ci, compact);
        appendDocumentPaths(items, ci, &tab, compact);
        items += ",\"tabIndex\":" + std::to_string(tab.index) + "}";
    }
    return "{\"ok\":true,\"cmd\":\"list_documents\",\"count\":" + std::to_string(tabs.size()) +
           ",\"currentDocumentId\":" + jsonStrOrNull(!current.empty(), current) +
           ",\"documents\":[" + items + "]}";
}

static std::string listDocumentsJson(const std::string &arg)
{
    if (!arg.empty() && arg != "compact")
        return errorJson("list_documents", "invalid_argument", "usage: list_documents [compact]");
    std::vector<DocumentTab> tabs;
    const ViewSearch vs = searchDocumentViews(&tabs);
    std::string error;
    auto result = documentListJson(tabs, vs.bestCurrent ? vs.best : nullptr, !arg.empty(), error);
    if (result.empty()) return errorJson("list_documents", "document_view_unavailable", error);
    return result;
}

static bool findMainWindowTabsController(uintptr_t exeBase, void *&tabsCtrlOut, int &tabCountOut)
{
    tabsCtrlOut = nullptr;
    tabCountOut = 0;
    if (exeBase < 0x10000) return false;
    for (QWidget *mw : QApplication::topLevelWidgets()) {
        if (!mw || classNameOf(mw) != "gp::gui::MainWindow") continue;
        uint64_t impl = 0, ctrl = 0;
        if (!readU64((uintptr_t)mw + 0x38, impl) || impl < 0x10000 ||
            !readU64(impl + 0x2D0, ctrl) || ctrl < 0x10000) continue;
        int count = 0;
        if (!safeCallI32(exeBase + RVA_EXE_TABCTL_COUNT, (void *)ctrl, count) || count <= 0)
            continue;
        tabsCtrlOut = (void *)ctrl;
        tabCountOut = count;
        return true;
    }
    return false;
}

static std::string activateDocumentJson(const std::string &docId)
{
    if (docId.empty() || docId.find_first_of(" \t") != std::string::npos)
        return errorJson("activate_document", "invalid_argument", "usage: activate_document <document_id>");
    std::vector<DocumentTab> tabs;
    searchDocumentViews(&tabs);
    for (const DocumentTab &tab : tabs) {
        ChainInfo ci;
        if (!resolveViewChain(ci, tab.view) || ensureDocumentId(ci.view, ci.idoc, ci.score) != docId)
            continue;
        if (!tab.stack || tab.index < 0)
            return errorJson("activate_document", "document_stack_unavailable");

        // Changing the tab emits synchronous signals that can destroy or replace widgets.
        QPointer<QWidget> target(tab.view), page(tab.page);
        QPointer<QStackedWidget> stack(tab.stack);
        QPointer<QTabWidget> owner;
        QPointer<QTabBar> bar;
        bool hasOwner = false, hasBar = false;
        const uintptr_t exeBase = moduleBase(nullptr);
        void *tabsCtrl = nullptr;
        int tabCount = 0;
        const bool native = findMainWindowTabsController(exeBase, tabsCtrl, tabCount);
        if (native) {
            if (tab.index >= tabCount)
                return errorJson("activate_document", "tab_index_out_of_range");
            // A failed call may already have emitted signals. Never switch twice.
            if (!safeCallVoidI32(exeBase + RVA_EXE_TABCTL_SET_INDEX_SYNC, tabsCtrl, tab.index))
                return errorJson("activate_document", "native_tab_switch_failed");
        } else {
            if (!findDocumentTabControls(tab, owner, bar))
                return errorJson("activate_document", "ambiguous_tab_control");
            hasOwner = !owner.isNull();
            hasBar = !bar.isNull();
            if (owner) owner->setCurrentIndex(tab.index);
            else if (bar) bar->setCurrentIndex(tab.index);
            if (!target || !page || !stack || stack->indexOf(page.data()) != tab.index)
                return errorJson("activate_document", "document_view_changed");
            if (stack->currentWidget() != page.data()) stack->setCurrentWidget(page.data());
        }

        ViewSearch after = searchDocumentViews();
        ChainInfo active;
        bool selected = target && stack && page && stack->indexOf(page.data()) == tab.index &&
                        stack->currentWidget() == page.data() &&
                        (!hasOwner || (owner && owner->currentIndex() == tab.index)) &&
                        (!hasBar || (bar && bar->currentIndex() == tab.index)) &&
                        after.bestCurrent && after.best == target.data() && resolveViewChain(active, after.best) &&
                        ensureDocumentId(active.view, active.idoc, active.score) == docId;
        if (native && selected) {
            int current = -1;
            selected = findMainWindowTabsController(exeBase, tabsCtrl, tabCount) &&
                       safeCallI32(exeBase + RVA_EXE_TABCTL_CURRENT, tabsCtrl, current) && current == tab.index;
        }
        std::string o = "{\"ok\":" + jsonBool(selected) + ",\"cmd\":\"activate_document\",\"documentId\":";
        appendJsonString(o, docId);
        o += native ? ",\"switchPath\":\"native_tabctl\"" : ",\"switchPath\":\"qt_fallback\"";
        o += ",\"isCurrent\":" + jsonBool(selected) + ",\"tabIndex\":" + std::to_string(tab.index);
        if (!selected) o += ",\"error\":\"document_not_current\"";
        return o + "}";
    }
    return errorJson("activate_document", "document_not_found", docId);
}

// Keep ownership in the GUI caller, outside the SEH frames. Copying the actual
// shared_ptr pins the IDocument even if close destroys the view synchronously.
static bool safeCopyDocumentPtr(const ChainInfo &ci, std::shared_ptr<void> &out) noexcept
{
    static_assert(sizeof(std::shared_ptr<void>) == 16, "GP8 x64 shared_ptr layout");
    uint64_t doc = 0, ctrl = 0;
    if (ci.impl < 0x10000 || ci.idoc < 0x10000 || ci.idocCtrl < 0x10000 ||
        !readU64(ci.impl + 0x98, doc) || doc != ci.idoc ||
        !readU64(ci.impl + 0xA0, ctrl) || ctrl != ci.idocCtrl) return false;
    __try {
        out = *reinterpret_cast<const std::shared_ptr<void> *>(ci.impl + 0x98);
        return (uintptr_t)out.get() == ci.idoc;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeResolveDocMgrBinding(uintptr_t exeBase, uintptr_t amutilsBase,
                                     std::shared_ptr<void> &svcOut, uintptr_t &bindingOut) noexcept
{
    bindingOut = 0;
    if (exeBase < 0x10000 || amutilsBase < 0x10000) return false;
    using KernelFn = void *(__cdecl *)();
    using ResolveFn = void (__cdecl *)(void **, std::shared_ptr<void> *);
    using BindingFn = void *(__cdecl *)(void *);
    __try {
        void *kernel = reinterpret_cast<KernelFn>(amutilsBase + RVA_AMUTILS_SVC_KERNEL)();
        if (!kernel) return false;
        reinterpret_cast<ResolveFn>(exeBase + RVA_EXE_RESOLVE_APP_SERVICE)(&kernel, &svcOut);
        if (!svcOut) return false;
        void *binding = reinterpret_cast<BindingFn>(exeBase + RVA_EXE_DOCMGR_BINDING)(svcOut.get());
        bindingOut = (uintptr_t)binding;
        return bindingOut >= 0x10000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCloseOneDocument(uintptr_t fn, void *binding, std::shared_ptr<void> *doc,
                                 int &closeState) noexcept
{
    using CloseOne = int (__cdecl *)(void *, std::shared_ptr<void> *, int, uint8_t);
    __try {
        // State 1 bypasses the save prompt. The caller must authorize any discard first.
        closeState = reinterpret_cast<CloseOne>(fn)(binding, doc, /*state=*/1, /*applyToAll=*/1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static std::string closeDocumentJson(const std::string &arg)
{
    const auto tokens = splitTokens(arg);
    if (tokens.empty() || tokens.size() > 2 || (tokens.size() == 2 && tokens[1] != "discard"))
        return errorJson("close_document", "invalid_argument", "usage: close_document <doc> [discard]");
    const std::string &docId = tokens[0];
    const bool discard = tokens.size() == 2;
    std::vector<DocumentTab> tabs;
    searchDocumentViews(&tabs);
    for (const DocumentTab &tab : tabs) {
        ChainInfo ci;
        if (!resolveViewChain(ci, tab.view) || ensureDocumentId(ci.view, ci.idoc, ci.score) != docId)
            continue;

        // A destructive operation requires the real boolean property on this tab.
        QVariant dirty;
        const bool isDirtyOk = readQtProperty(reinterpret_cast<QObject *>(ci.idoc), "isDirty", dirty) &&
                               dirty.type() == QVariant::Bool;
        if (!isDirtyOk) return errorJson("close_document", "dirty_state_unknown", docId);
        const bool isDirty = dirty.toBool();
        if (isDirty && !discard) return errorJson("close_document", "unsaved_changes", docId);
        WriteCtx w;
        std::string err;
        if (makeWriteCtx(ci, w, err) && readMacroDepth((uintptr_t)w.commandStack) != 0)
            return errorJson("close_document", "close_while_macro", docId);

        QPointer<QWidget> target(ci.view); // Register before closeOneDocument can destroy it.
        const uintptr_t targetIdoc = ci.idoc;
        std::shared_ptr<void> localDocSp;
        if (!safeCopyDocumentPtr(ci, localDocSp))
            return errorJson("close_document", "document_pointer_unavailable", docId);
        const uintptr_t exeBase = moduleBase(nullptr);
        const uintptr_t amutilsBase = moduleBase(L"AMUtils.dll");
        std::shared_ptr<void> appSvc;
        uintptr_t mgrBinding = 0;
        if (!safeResolveDocMgrBinding(exeBase, amutilsBase, appSvc, mgrBinding))
            return errorJson("close_document", "document_manager_unavailable");
        int closeState = 0;
        const bool called = safeCloseOneDocument(exeBase + RVA_EXE_DOCMGR_CLOSE_ONE, (void *)mgrBinding,
                                                 &localDocSp, closeState);
        // Release our local shared_ptr BEFORE pumping DeferredDelete so the document can finish teardown.
        localDocSp.reset();
        appSvc.reset();
        // Most views disappear synchronously or on the first DeferredDelete.
        // A guarded pointer is only a fast wake-up hint. A replacement view can
        // still refer to the document, so verify identities once after pumping.
        if (called) {
            for (DWORD delay : {0u, 5u, 10u, 15u, 25u, 25u, 25u, 25u}) {
                if (!target) break;
                if (delay) Sleep(delay);
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                if (target) QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 15);
            }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        std::vector<DocumentTab> afterTabs;
        searchDocumentViews(&afterTabs);
        bool present = false, verified = true;
        for (const DocumentTab &remaining : afterTabs) {
            ChainInfo other;
            const bool resolved = resolveViewChain(other, remaining.view);
            if (other.idoc == targetIdoc ||
                (resolved && ensureDocumentId(other.view, other.idoc, other.score) == docId)) {
                present = true;
                break;
            }
            if (!resolved) verified = false;
        }
        const bool closed = called && verified && !present;
        std::string o = "{\"ok\":" + jsonBool(closed) + ",\"cmd\":\"close_document\",\"documentId\":";
        appendJsonString(o, docId);
        o += ",\"closed\":" + jsonBool(closed) + ",\"discardedUnsaved\":" + jsonBool(closed && isDirty);
        o += ",\"closeState\":" + jsonOptInt(called, closeState);
        o += ",\"remainingDocuments\":" + std::to_string(afterTabs.size());
        if (present) o += ",\"error\":\"close_not_effective\"";
        else if (!called) o += ",\"error\":\"close_one_document_seh\"";
        else if (!verified) o += ",\"error\":\"close_verification_unavailable\"";
        return o + "}";
    }
    return errorJson("close_document", "document_not_found", docId);
}
