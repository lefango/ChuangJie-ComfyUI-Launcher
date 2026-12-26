(() => {
  "use strict";
  // Independent of app.js state and routing. All IO goes through the host bridge.
  const $ = selector => document.querySelector(selector);
  const page = $("#page-model-lora");
  if (!page) return;
  const clone = value => JSON.parse(JSON.stringify(value));
  function stable(value) {
    if (Array.isArray(value)) return `[${value.map(stable).join(",")}]`;
    if (value && typeof value === "object") return `{${Object.keys(value).sort().map(k => `${JSON.stringify(k)}:${stable(value[k])}`).join(",")}}`;
    return JSON.stringify(value);
  }
  const failure = (message, code = "error") => Object.assign(new Error(message), { code });
  const pending = new Map();
  const covers = new Map();
  let environmentId = "", environmentName = "", identity = null, epoch = 0;
  let queryVersion = 0, sequence = 0, connecting = null, editor = null, confirmAction = null;
  let categories = [], items = [], total = 0, offset = 0, limit = 24, filter = "all", categoryId = "", searchTimer;
  let connected = false, mode = "error", storageWarning = "", requestBusy = false, syncState = "ready";
  const draftMemory = new Map();
  const prefix = "chuangjie-launcher-lora-draft:v1:";

  function node(tag, text, className) {
    const element = document.createElement(tag);
    if (text !== undefined) element.textContent = text;
    if (className) element.className = className;
    return element;
  }
  function button(text, handler, attrs = {}) {
    const element = node("button", text, "button"); element.type = "button";
    Object.entries(attrs).forEach(([key, value]) => element.setAttribute(key, value));
    element.addEventListener("click", handler); return element;
  }
  function status(text, state = mode) {
    $("#loraStatus").textContent = text; $("#loraStatus").parentElement.dataset.mode = state;
  }
  function connectionStatus() {
    if (identity?.capabilities?.crossProcessLock === false) {
      status("离线只读：需升级共享服务。草稿可查看并保留，暂不允许保存。", "readonly"); return;
    }
    if (syncState === "conflict") { status("冲突：草稿已保留，请读取最新资料并人工复核。", "conflict"); return; }
    if (syncState === "syncing") { status("同步中：正在将确认的修改提交到当前同一资料库。", "syncing"); return; }
    if (syncState === "synced") { status("已同步：修改已提交到当前同一资料库；列表每 5 秒刷新。", "synced"); return; }
    status(mode === "online" ? "在线已连接：正在使用当前同一资料库；尚无本次修改提交。" : "离线可编辑：可直接编辑当前同一资料库；每 5 秒刷新列表。", "ready");
  }
  function canWrite() { return connected && identity && identity.capabilities?.crossProcessLock !== false; }
  function sameContext(context) { return context.epoch === epoch && context.environmentId === environmentId; }
  function context() { return { epoch, environmentId, identity: stable(identity) }; }

  function request(operation, options = {}, timeout = ["lora", "category", "delete-empty-category", "delete-lora-file"].includes(operation) ? 130000 : 45000) {
    return new Promise((resolve, reject) => {
      if (!environmentId) { reject(failure("尚未选择环境，请先在启动器中选择环境。", "environment")); return; }
      const bridge = window.chrome?.webview;
      if (!bridge) { reject(failure("未连接启动器宿主，请在启动器中打开此页面。", "bridge")); return; }
      const requestId = `lora-${Date.now()}-${++sequence}`;
      if (operation !== "describe" && !identity) { reject(failure("尚未核实资料库身份，请重试连接。", "identity")); return; }
      const payload = { ...options, requestId, environmentId, operation };
      if (operation !== "describe") payload.expectedIdentity = clone(identity);
      const timer = setTimeout(() => {
        pending.delete(requestId);
        reject(failure("连接超时。写入结果可能尚未确认；草稿已保留，请读取最新资料后复核。", "timeout"));
      }, timeout);
      pending.set(requestId, { resolve, reject, timer, context: context(), operation });
      try { bridge.postMessage({ command: "lora.request", payload }); }
      catch (error) { clearTimeout(timer); pending.delete(requestId); reject(failure(error.message, "bridge")); }
    });
  }

  function onResult(message) {
    const job = pending.get(message.requestId);
    if (!job || message.environmentId !== job.context.environmentId || !sameContext(job.context)) return;
    pending.delete(message.requestId); clearTimeout(job.timer);
    if (job.operation !== "describe" && message.identity != null && identity != null && stable(message.identity) !== job.context.identity) {
      connected = false;
      job.reject(failure("资料库身份已变化，草稿仍保存在原资料库。请重新连接后操作。", "identity")); return;
    }
    if (!message.ok || message.mode === "conflict" || message.mode === "error") {
      if (message.mode === "conflict") { syncState = "conflict"; connectionStatus(); }
      job.reject(failure(typeof message.error === "string" ? message.error : message.error?.message || "资料库操作失败，请重试。",
        message.mode === "conflict" ? "conflict" : String(message.code || "error").toLowerCase()));
      return;
    }
    mode = message.mode === "online" ? "online" : "offline";
    job.resolve(message);
  }

  function cancelPending() {
    pending.forEach(job => { clearTimeout(job.timer); job.reject(failure("环境或资料库已切换，草稿保留在原位置。", "switched")); });
    pending.clear();
  }
  function closeEditors() {
    if (editor) saveDraft();
    $("#loraConfirmDialog").close(); confirmAction = null;
    $("#loraCategoryDialog").close(); $("#loraEditDialog").close(); editor = null;
  }
  function resetContext() {
    closeEditors(); epoch++; queryVersion++; cancelPending();
    covers.clear(); connected = false; connecting = null; identity = null;
    syncState = "ready";
    categories = []; items = []; total = 0; offset = 0; categoryId = "";
    render();
  }
  function receive(event) {
    const message = event.data;
    if (!message || typeof message !== "object") return;
    if (message.type === "lora.result") { onResult(message); return; }
    if (message.type !== "snapshot" || !message.state) return;
    const state = message.state;
    const next = String(state.currentProfileId || "");
    const profile = state.profiles?.find(p => String(p.id) === next);
    environmentName = profile?.name || next;
    if (next !== environmentId) {
      resetContext(); environmentId = next;
      status(next ? "正在连接资料库…" : "尚未选择环境，请先在启动器中选择环境。");
      if (next && page.classList.contains("active")) void refresh(true);
    }
    $("#loraEnvironment").textContent = `当前环境：${environmentName || "未选择"}`;
  }

  async function describe() {
    const stamp = context();
    const message = await request("describe");
    if (!sameContext(stamp)) return false;
    const next = message.identity ?? message.result?.identity;
    if (next == null || next === "" || (typeof next === "object" && !Object.keys(next).length)) {
      throw failure("宿主未提供资料库身份，已停用编辑。请重试连接。", "identity");
    }
    if (identity !== null && stable(next) !== stable(identity)) {
      resetContext(); status("资料库已切换，原草稿已分开保留。");
    }
    identity = clone(next); connected = true; return true;
  }
  async function refresh(force = false, interactive = false) {
    if (!environmentId || editor?.saving) return;
    if (connecting) return connecting;
    const stamp = context();
    const work = (async () => {
      try {
        if (!connected || force) { if (!await describe()) return; }
        await loadLibrary();
        if (interactive && editor && !editor.needsReview) editorStatus("连接已恢复，草稿内容保持不变。可以继续编辑或保存。");
      } catch (error) {
        if (error.code === "switched" || stamp.environmentId !== environmentId) return;
        connected = false; status(`连接失败：${error.message} 点击“重试连接”恢复。`, "error");
        if (interactive && editor) editorStatus(`连接失败：${error.message}\n编辑内容保持不变，可点击“重试连接”。`);
        renderAvailability();
      }
    })();
    connecting = work;
    try { await work; } finally { if (connecting === work) connecting = null; }
  }
  function query() { return { category: filter === "uncategorized" ? "uncategorized" : filter === "categories" ? categoryId : "", q: $("#loraSearch").value.trim(), offset, limit, refresh: true }; }
  function restoreCategory(nextCategories) {
    if (filter !== "categories" || !categoryId || nextCategories.some(c => c.id === categoryId)) return false;
    const seen = new Set();
    while (categoryId && !nextCategories.some(c => c.id === categoryId) && !seen.has(categoryId)) {
      seen.add(categoryId); categoryId = categories.find(c => c.id === categoryId)?.parent || "";
    }
    if (seen.has(categoryId)) categoryId = "";
    offset = 0;
    return true;
  }
  async function loadLibrary() {
    const stamp = context(), version = ++queryVersion;
    requestBusy = true; renderAvailability();
    if (syncState !== "conflict" && syncState !== "syncing") status("同步中：正在读取当前同一资料库，编辑内容保持不变。", "syncing");
    try {
      let message;
      try { message = await request("library", { query: query() }); }
      catch (error) {
        // The shared service rejects a category removed by another UI. Read
        // category metadata once, then return to the closest surviving parent.
        if (!sameContext(stamp) || version !== queryVersion || filter !== "categories" || !categoryId || !["invalid", "http_400"].includes(error.code)) throw error;
        const latest = await request("library", { query: { category: "", q: "", offset: 0, limit: 1, refresh: true } });
        if (!sameContext(stamp) || version !== queryVersion) return;
        if (!Array.isArray(latest.result?.categories) || !restoreCategory(latest.result.categories.filter(c => c.scope === "lora"))) throw error;
        categories = latest.result.categories.filter(c => c.scope === "lora");
        await loadLibrary(); return;
      }
      if (!sameContext(stamp) || version !== queryVersion) return;
      const result = message.result;
      if (!result || !Array.isArray(result.items) || !Array.isArray(result.categories)) throw failure("资料库返回格式不完整，请重试。");
      const nextCategories = result.categories.filter(c => c.scope === "lora");
      if (restoreCategory(nextCategories)) { categories = nextCategories; await loadLibrary(); return; }
      categories = nextCategories;
      items = result.items; total = Number(result.total) || 0;
      offset = Number(result.offset) || 0; limit = Number(result.limit) || 24;
      if (offset >= total && offset > 0) { offset = Math.max(0, Math.floor((total - 1) / limit) * limit); await loadLibrary(); return; }
      connected = true; connectionStatus(); render();
    } finally {
      if (version === queryVersion) { requestBusy = false; renderAvailability(); }
    }
  }
  function runRead() {
    void (async () => { if (connecting) await connecting; await refresh(); })().catch(() => {});
  }
  function selectFilter(next, id = "") {
    filter = next; categoryId = id; offset = 0;
    ["All", "Uncategorized", "Categories"].forEach((name, i) => {
      const selected = ["all", "uncategorized", "categories"][i] === filter;
      const tab = $(`#loraFilter${name}`); tab.classList.toggle("active", selected);
      tab.setAttribute("aria-selected", String(selected)); tab.tabIndex = selected ? 0 : -1;
      if (selected) $("#loraFilterPanel").setAttribute("aria-labelledby", tab.id);
    });
    render(); runRead();
  }
  function categoryPath(id) {
    const names = [], seen = new Set(); let cursor = id;
    while (cursor && !seen.has(cursor)) {
      seen.add(cursor); const entry = categories.find(c => c.id === cursor);
      if (!entry) { names.unshift(cursor); break; }
      names.unshift(entry.name); cursor = entry.parent;
    }
    return names.join(" / ");
  }
  function renderAvailability() {
    $("#createLoraCategory").disabled = !canWrite();
    $("#loraPrev").disabled = requestBusy || offset === 0 || !connected;
    $("#loraNext").disabled = requestBusy || offset + limit >= total || !connected;
    $("#loraResults").setAttribute("aria-busy", String(requestBusy));
    editorControls();
  }
  function coverImage(key, parent) {
    if (!key) return;
    const image = node("img", undefined, "lora-card-image"); image.alt = "封面"; image.hidden = true;
    parent.prepend(image); const stamp = context();
    if (!covers.has(key)) {
      const loading = request("cover", { body: { key } }).then(message => {
        const data = message.result;
        if (data?.mime !== "image/png" || typeof data.data !== "string" || data.data.length > 3 * 1024 * 1024 || !/^[A-Za-z0-9+/=\r\n]+$/.test(data.data)) throw failure("封面数据无效。");
        return `data:image/png;base64,${data.data}`;
      });
      covers.set(key, loading);
      loading.catch(() => { if (covers.get(key) === loading) covers.delete(key); });
    }
    covers.get(key).then(src => {
      if (!sameContext(stamp) || !image.isConnected) return;
      image.src = src; image.hidden = false; parent.querySelector(".lora-card-placeholder")?.remove();
    }).catch(() => { image.alt = "封面读取失败，刷新列表可重试"; });
  }
  function render() {
    const results = $("#loraResults"), crumbs = $("#loraBreadcrumbs");
    results.replaceChildren(); crumbs.replaceChildren();
    if (filter === "categories") {
      const parentId = categories.find(c => c.id === categoryId)?.parent || "";
      crumbs.append(button(categoryId ? "返回上一级" : "全部分类", () => selectFilter("categories", parentId)));
      const currentCategory = categories.find(c => c.id === categoryId);
      if (currentCategory) crumbs.append(button(currentCategory.name, () => selectFilter("categories", currentCategory.id)));
      const grid = node("div", undefined, "lora-grid lora-category-grid");
      categories.filter(c => (c.parent || "") === categoryId).forEach(c => {
        const card = node("article", undefined, "lora-card lora-category-card");
        const open = button("", () => selectFilter("categories", c.id), {
          "data-category-open": c.id, "aria-label": `进入分类：${c.name}`
        });
        open.className = "lora-category-open";
        open.append(node("div", "分类", "lora-card-placeholder"));
        const copy = node("div", undefined, "lora-card-copy");
        const name = button(c.name, () => selectFilter("categories", c.id));
        name.className = "lora-category-nameplate"; name.title = c.name;
        const actions = node("div", undefined, "lora-card-actions");
        actions.append(button("编辑", () => openEditor("category", c), { "data-category-edit": c.id }));
        copy.append(name, actions); card.append(open, copy); grid.append(card); coverImage(c.cover, open);
      });
      results.append(grid);
    }
    const categoryOverview = filter === "categories" && !categoryId && !$("#loraSearch").value.trim();
    if (!categoryOverview) {
      const grid = node("div", undefined, "lora-grid");
      items.forEach(item => {
        const card = node("article", undefined, "lora-card"); card.append(node("div", "无封面", "lora-card-placeholder"));
        const copy = node("div", undefined, "lora-card-copy");
        const name = node("strong", item.name || item.file); name.title = name.textContent;
        const file = node("small", (item.missing ? "文件缺失 · " : "") + item.file); file.title = file.textContent;
        copy.append(name, file);
        copy.append(button("编辑资料", () => openEditor("lora", item), { "data-lora-edit": item.id || item.file }));
        card.append(copy); grid.append(card); coverImage(item.cover, card);
      });
      results.append(grid);
      if (!items.length && connected) results.append(node("p", "没有匹配的 LoRA。可调整搜索或分类。", "lora-empty"));
    } else if (!categories.length) results.append(node("p", "暂无分类，点击“创建分类”开始。", "lora-empty"));
    $("#loraPageInfo").textContent = categoryOverview ? `共 ${categories.length} 个分类` : `共 ${total} 个 LoRA · 第 ${Math.floor(offset / limit) + 1} 页`;
    $("#loraPagination").hidden = categoryOverview;
    renderDrafts(); renderAvailability();
  }

  function draftRoot() {
    const { comfyPath, userDirectory, userId, libraryPath } = identity || {};
    return `${prefix}${encodeURIComponent(stable({ environmentId, comfyPath, userDirectory, userId, libraryPath }))}:`;
  }
  function reviewIdentity(value) { return stable({ roots: value?.roots, capabilities: value?.capabilities }); }
  function draftKey(kind, base) { return `${draftRoot()}${kind}:${encodeURIComponent(base.id || base.file || "new")}`; }
  function storageGet(key) {
    if (draftMemory.has(key)) return draftMemory.get(key);
    try { const value = JSON.parse(localStorage.getItem(key) || "null"); if (value?.version === 1) return value; }
    catch { storageWarning = "草稿存储不可读。请保留窗口并复制未保存内容。"; }
    return null;
  }
  function saveDraft() {
    if (!editor || editor.saving || !sameContext(editor.context)) return;
    const data = { version: 1, kind: editor.kind, base: editor.base, values: editor.values, coverData: editor.coverData || null,
      needsReview: !!editor.needsReview, identity: editor.draftIdentity, relinkedFrom: editor.relinkedFrom || null, updatedAt: Date.now() };
    draftMemory.set(editor.key, clone(data));
    try { localStorage.setItem(editor.key, JSON.stringify(data)); storageWarning = ""; }
    catch { storageWarning = "草稿无法写入本机存储（可能空间不足），仅保留在当前窗口内存；关闭或重启会丢失，请先复制。"; }
    $("#loraStorageWarning").textContent = storageWarning;
    if (storageWarning) editorStatus("本机草稿未保存。");
  }
  function removeDraft(key) {
    draftMemory.delete(key);
    try { localStorage.removeItem(key); } catch { storageWarning = "草稿清理失败，重启后可能仍出现旧草稿，请复核。"; }
  }
  function renderDrafts() {
    const area = $("#loraDrafts"); area.replaceChildren();
    if (!identity) return;
    const keys = new Set([...draftMemory.keys()].filter(k => k.startsWith(draftRoot())));
    try { for (let i = 0; i < localStorage.length; i++) { const key = localStorage.key(i); if (key?.startsWith(draftRoot())) keys.add(key); } } catch { /* The active editor displays storage failure. */ }
    keys.forEach(key => {
      const saved = storageGet(key);
      if (saved) area.append(button(`恢复${saved.kind === "category" ? "分类" : "LoRA"}草稿：${saved.values.name || "未命名"}`, () => {
        const latest = saved.kind === "category" ? categories.find(c => c.id === saved.base.id) : items.find(item => item.id === saved.base.id || item.file === saved.base.file);
        openEditor(saved.kind, latest || saved.base, key);
      }));
    });
  }
  function valuesFor(kind, record) {
    if (kind === "category") return { name: record.name || "", scope: "lora", parent: record.parent || null, cover: record.cover || null };
    return { name: record.name || "", notes: record.notes || "", trigger: record.trigger || "", categories: [...(record.categories || [])], cover: record.cover || null };
  }
  function renderSavedEdits() {
    const area = $("#loraSavedEdits"), list = $("#loraSavedEditList");
    list.replaceChildren(); area.open = false; area.hidden = true;
    if (editor?.kind !== "lora" || !identity) return;
    const keys = new Set([...draftMemory.keys()].filter(k => k.startsWith(draftRoot())));
    try { for (let i = 0; i < localStorage.length; i++) { const key = localStorage.key(i); if (key?.startsWith(draftRoot())) keys.add(key); } } catch { /* storageGet reports unreadable drafts. */ }
    keys.forEach(key => {
      const saved = storageGet(key);
      if (key === editor.key || saved?.kind !== "lora" || !saved.base || !saved.values) return;
      list.append(button(`${saved.values.name || "未命名"} · ${saved.base.file || "原记录"}`, () => {
        const latest = items.find(item => item.id === saved.base.id || item.file === saved.base.file);
        openEditor("lora", latest || saved.base, key);
      }));
    });
    area.hidden = !list.childElementCount;
  }
  function editorDialog() { return $(editor?.kind === "category" ? "#loraCategoryDialog" : "#loraEditDialog"); }
  function editorStatus(text) {
    if (!editor) return;
    const target = $(editor.kind === "category" ? "#loraCategoryStatus" : "#loraEditStatus");
    target.textContent = text + (storageWarning ? `\n${storageWarning}` : "");
    target.dataset.important = String(!!storageWarning || !!editor.needsReview || !canWrite() || /失败|冲突|超时|请填写|只读|尚未关联|不能确认|无法|未保存|未确认|请复核/.test(text));
  }
  function editorControls() {
    $("#loraCategoryDialog").dataset.needsReview = String(!!editor?.needsReview);
    $("#loraCategoryDialog").dataset.needsRecovery = String(!connected);
    const blocked = !editor || editor.saving || editor.coverBusy || editor.needsReview || !canWrite();
    $("#loraEditSave").disabled = blocked;
    $("#loraCategoryForm button[type=submit]").disabled = blocked;
    $("#loraCategoryDelete").hidden = !editor || editor.kind !== "category" || editor.base.revision <= 0;
    $("#loraCategoryDelete").disabled = blocked;
    $("#loraEditDelete").hidden = !editor || editor.kind !== "lora" || !editor.base.file || editor.base.legacy;
    $("#loraEditDelete").disabled = blocked || !!editor?.base.missing;
    $("#loraEditLatest").disabled = !editor || editor.saving;
    $("#loraRelinkOpen").disabled = !editor || editor.saving;
    $("#loraCategoryLatest").disabled = !editor || editor.saving;
  }
  function openEditor(kind, record, restoreKey) {
    if (!connected || !identity) { status("尚未连接资料库，请先重试连接。", "error"); return; }
    closeEditors();
    if (kind === "category" && !record.id) record = { ...record, id: crypto.randomUUID().replaceAll("-", ""), revision: 0 };
    const key = restoreKey || draftKey(kind, record), saved = storageGet(key);
    editor = { kind, base: clone(saved?.base || record), values: clone(saved?.values || valuesFor(kind, record)),
      key, coverData: saved?.coverData || null, context: context(), needsReview: !!saved?.needsReview, saving: false, latest: null };
    editor.draftIdentity = clone(saved?.identity || identity);
    editor.relinkedFrom = saved?.relinkedFrom || null;
    if (saved?.identity && reviewIdentity(saved.identity) !== reviewIdentity(identity)) editor.needsReview = true;
    [$("#loraEditDialog"), $("#loraCategoryDialog")].forEach(dialog => dialog.querySelectorAll("input,select,textarea,button").forEach(element => element.disabled = false));
    if (saved && (record.revision !== saved.base.revision)) editor.needsReview = true;
    $("#loraLatestPanel").hidden = true; $("#loraCategoryLatestPanel").hidden = true;
    $("#loraRelinkPanel").hidden = true;
    $("#loraEditReview").textContent = "已复核最新资料，保留草稿";
    if (kind === "category") {
      $("#loraCategoryDialog").dataset.creating = String(record.revision <= 0);
      $("#loraCategoryTitle").textContent = record.revision > 0 ? "编辑分类" : "创建分类";
      $("#loraCategorySubtitle").textContent = record.revision > 0 ? "LoRA 分类" : "填写名称后直接创建分类。";
      $("#loraCategoryParent").closest("label").hidden = record.revision <= 0;
      $("#loraCategoryName").value = editor.values.name;
      $("#loraCategoryParent").replaceChildren(node("option", "顶层分类")); $("#loraCategoryParent option").value = "";
      const excluded = new Set(record.id ? [record.id] : []);
      for (let i = 0; i < categories.length; i++) categories.forEach(c => { if (excluded.has(c.parent)) excluded.add(c.id); });
      categories.filter(c => !excluded.has(c.id)).forEach(c => { const option = node("option", categoryPath(c.id)); option.value = c.id; $("#loraCategoryParent").append(option); });
      $("#loraCategoryParent").value = editor.values.parent || "";
      $("#loraCategoryDialog").showModal(); $("#loraCategoryName").focus();
    } else {
      $("#loraEditName").value = editor.values.name; $("#loraEditFile").value = editor.base.file;
      $("#loraEditNotes").value = editor.values.notes; $("#loraEditTrigger").value = editor.values.trigger;
      renderCategoryChecks(); renderSavedEdits(); $("#loraEditDialog").showModal(); $("#loraEditName").focus();
    }
    renderEditorCover(); editorStatus(!canWrite() ? "离线只读：需升级共享服务。可查看与保留草稿，暂不能保存。" : editor.needsReview ? "草稿对应记录、模型目录或可写能力已变化，或上次写入结果未确认。请读取最新资料，保留草稿后复核。" : saved ? "已恢复本机草稿；尚未写入资料库。" : "修改自动保留为本机草稿；点击保存后写入资料库。");
    editorControls();
    // Create hides the manual read/retry controls. Uncertain writes must still
    // reach the existing explicit review flow without discarding the draft.
    if (kind === "category" && record.revision <= 0 && editor.needsReview) void readLatest();
  }
  function renderCategoryChecks() {
    const checks = $("#loraEditCategories"); checks.replaceChildren();
    const ids = [...new Set([...categories.map(c => c.id), ...editor.values.categories])];
    ids.forEach(id => {
      const label = node("label"), check = node("input"); check.type = "checkbox"; check.value = id;
      check.checked = editor.values.categories.includes(id);
      check.addEventListener("change", () => {
        if (check.checked && !editor.values.categories.includes(id)) editor.values.categories.push(id);
        else if (!check.checked) editor.values.categories = editor.values.categories.filter(value => value !== id);
        saveDraft();
      });
      label.append(check, document.createTextNode(categoryPath(id))); checks.append(label);
    });
    if (!ids.length) checks.append(node("small", "暂无分类，保存后可创建分类再分配。"));
  }
  function renderEditorCover() {
    if (!editor) return;
    const image = $(editor.kind === "category" ? "#loraCoverPreview" : "#loraEditCoverPreview");
    const empty = $(editor.kind === "category" ? "#loraCoverEmpty" : "#loraEditCoverEmpty");
    image.hidden = true; image.removeAttribute("src"); empty.hidden = false;
    if (editor.coverData) { image.src = `data:image/png;base64,${editor.coverData}`; image.hidden = false; empty.hidden = true; }
    else if (editor.values.cover) {
      const current = editor;
      void request("cover", { body: { key: editor.values.cover } }).then(message => {
        if (editor !== current || !sameContext(current.context)) return;
        if (message.result?.mime !== "image/png" || typeof message.result.data !== "string") throw failure("封面数据无效。");
        image.src = `data:image/png;base64,${message.result.data}`; image.hidden = false; empty.hidden = true;
      }).catch(error => { if (editor === current) editorStatus(`封面读取失败：${error.message}；原封面引用保留。`); });
    }
  }
  async function chooseCover(input) {
    const file = input.files[0], current = editor;
    if (!file || !current) return;
    current.coverBusy = true; editorControls(); editorStatus("正在准备封面…");
    try {
      if (!file.type.startsWith("image/") || file.size > 20 * 1024 * 1024) throw failure("请选择不超过 20MiB 的图片；保存时将缩为 512px PNG。");
      const source = await new Promise((resolve, reject) => { const reader = new FileReader(); reader.onload = () => resolve(reader.result); reader.onerror = () => reject(failure("图片读取失败。")); reader.readAsDataURL(file); });
      const image = await new Promise((resolve, reject) => { const image = new Image(); image.onload = () => resolve(image); image.onerror = () => reject(failure("图片无法解码，请更换图片。")); image.src = source; });
      const scale = Math.min(1, 512 / Math.max(image.naturalWidth, image.naturalHeight));
      const canvas = document.createElement("canvas"); canvas.width = Math.max(1, Math.round(image.naturalWidth * scale)); canvas.height = Math.max(1, Math.round(image.naturalHeight * scale));
      canvas.getContext("2d").drawImage(image, 0, 0, canvas.width, canvas.height);
      const data = canvas.toDataURL("image/png").split(",")[1];
      if (!data || data.length > 2796200) throw failure("封面超过 2MiB，请换用较小的图片。");
      if (editor !== current || !sameContext(current.context)) return;
      editor.coverData = data; saveDraft(); renderEditorCover(); editorStatus("封面已暂存本机草稿，将在保存时上传。");
    } catch (error) { if (editor === current) editorStatus(error.message); }
    finally { input.value = ""; if (editor === current) { current.coverBusy = false; editorControls(); } }
  }
  function clearCover() { if (!editor) return; editor.coverData = null; editor.values.cover = null; saveDraft(); renderEditorCover(); }

  function saveEditor() {
    if (!editor || editor.saving || editor.coverBusy || editor.needsReview || !canWrite()) return;
    if (!editor.values.name.trim()) { editorStatus("请填写名称。"); return; }
    saveDraft(); const current = editor;
    const body = { ...clone(current.values), revision: current.base.revision || 0 };
    if (current.base.id) body.id = current.base.id;
    if (current.kind === "lora") {
      body.file = current.base.file;
      for (const key of ["strength_model", "strength_clip"]) if (Object.hasOwn(current.base, key)) body[key] = current.base[key];
    }
    void commit(current, body);
  }
  function askDelete() {
    const current = editor;
    if (!current || current.saving || current.coverBusy || current.needsReview || !canWrite()) return;
    const category = current.kind === "category";
    if (category ? current.base.revision <= 0 : !current.base.file || current.base.legacy || current.base.missing) return;
    saveDraft();
    const body = category ? { id: current.base.id, revision: current.base.revision }
      : { file: current.base.file, revision: current.base.revision || 0 };
    const operation = category ? "delete-empty-category" : "delete-lora-file";
    $("#loraConfirmTitle").textContent = "是否删除";
    $("#loraConfirmCopy").textContent = category
      ? "是否删除分类“" + current.base.name + "”？仅可删除空分类。"
      : "是否删除 LoRA“" + current.base.name + "”及其本地文件和专属附件？";
    $("#loraConfirmSave").textContent = "确认删除";
    $("#loraConfirmSave").disabled = false;
    confirmAction = () => commit(current, body, operation);
    $("#loraConfirmDialog").showModal(); $("#loraConfirmCancel").focus();
  }
  async function commit(current, body, operation = current.kind) {
    if (editor !== current || !sameContext(current.context) || current.saving || current.coverBusy || current.needsReview || !canWrite()) return;
    current.saving = true; editorControls(); $("#loraConfirmSave").disabled = true; $("#loraConfirmCancel").disabled = true;
    syncState = "syncing"; connectionStatus(); editorStatus("同步中：正在保存修改，请等待完成。草稿保持不变。");
    // Freeze the editor while this exact confirmed snapshot is in flight.
    editorDialog().querySelectorAll("input,select,textarea,button").forEach(element => element.disabled = true);
    const deleting = operation === "delete-empty-category" || operation === "delete-lora-file";
    let mutationStarted = false;
    try {
      if (current.coverData && !deleting) {
        const uploaded = await request("covers", { body: { data: current.coverData } });
        if (!sameContext(current.context) || editor !== current) return;
        if (!uploaded.result?.cover) throw failure("封面上传未返回引用，资料未保存。");
        body.cover = uploaded.result.cover;
      }
      mutationStarted = true;
      await request(operation, { body, confirmed: true });
      if (!sameContext(current.context) || editor !== current) return;
      if (operation === "delete-empty-category" && categoryId === current.base.id) { categoryId = current.base.parent || ""; offset = 0; }
      removeDraft(current.key); editor = null; $("#loraConfirmDialog").close();
      $("#loraEditDialog").close(); $("#loraCategoryDialog").close();
      syncState = "synced"; connectionStatus(); await refresh();
    } catch (error) {
      if (editor !== current || !sameContext(current.context)) return;
      current.saving = false;
      if (["bridge", "bridge_error", "timeout", "identity", "environment_mismatch", "server_running", "offline_unproven", "service_missing", "service_upgrade_required"].includes(error.code)) connected = false;
      if (error.code === "conflict" || error.code === "409" || (mutationStarted && !["request_error", "invalid", "http_400", "http_403"].includes(error.code))) current.needsReview = true;
      syncState = current.needsReview ? "conflict" : "ready"; connectionStatus();
      saveDraft(); $("#loraConfirmDialog").close();
      editorStatus(`${current.needsReview ? "冲突或写入结果未确认" : "保存失败"}：${error.message}\n草稿已保留；不会自动重试写入。${current.needsReview ? "请读取最新资料并复核。" : "可修改或手动重新保存。"}`);
      renderAvailability();
    } finally {
      if (editor === current) {
        current.saving = false;
        editorDialog().querySelectorAll("input,select,textarea,button").forEach(element => element.disabled = false);
        $("#loraEditFile").readOnly = true; editorControls();
        if (current.kind === "category" && current.base.revision <= 0 && current.needsReview) void readLatest();
      }
      confirmAction = null;
      $("#loraConfirmCancel").disabled = false;
    }
  }
  async function readLatest() {
    if (!editor || editor.saving) return;
    const current = editor, version = current.readVersion = (current.readVersion || 0) + 1;
    current.needsReview = true; current.relinkChoice = false; current.relink = null;
    $("#loraRelinkPanel").hidden = true;
    $("#loraEditReview").textContent = "已复核最新资料，保留草稿";
    saveDraft(); editorControls();
    current.latest = null;
    $(current.kind === "category" ? "#loraCategoryLatestPanel" : "#loraLatestPanel").hidden = true;
    editorStatus("正在读取最新资料，草稿保持不变…");
    try {
      let latest = null;
      for (let start = 0; start < 100000; start += 200) {
        const response = await request("library", { query: { category: "", q: "", offset: start, limit: 200, refresh: true } });
        if (editor !== current || !sameContext(current.context) || current.readVersion !== version) return;
        if (current.kind === "category") { latest = response.result.categories.find(c => c.id === current.base.id); break; }
        latest = response.result.items.find(item => item.id === current.base.id || item.file === current.base.file);
        if (latest || start + 200 >= response.result.total) break;
      }
      if (!latest && current.kind === "category" && current.base.revision === 0) {
        latest = { ...current.base, revision: 0 };
        editorStatus("资料库未找到此新分类 ID。请复核后使用同一 ID 重试，避免重复创建。");
      }
      if (!latest) throw failure("原记录已不存在或已改名。草稿已保留，请核对资料库后重新选择记录。");
      current.latest = clone(latest);
      const panel = $(current.kind === "category" ? "#loraCategoryLatestPanel" : "#loraLatestPanel"); panel.hidden = false;
      panel.querySelector("pre").textContent = JSON.stringify(latest, null, 2);
      editorStatus("已读取最新资料，编辑框仍是你的草稿。请对照后点击“已复核最新资料，保留草稿”再保存。");
    } catch (error) { if (editor === current && current.readVersion === version) editorStatus(`读取最新资料失败：${error.message} 草稿保留，可重试读取，或人工重新关联当前记录。`); }
  }
  function openRelink() {
    if (!editor || editor.saving || editor.kind !== "lora") return;
    editor.readVersion = (editor.readVersion || 0) + 1;
    editor.needsReview = true; editor.latest = null; editor.relinkChoice = false;
    editor.relink = { offset: 0, version: 0 };
    $("#loraLatestPanel").hidden = true; $("#loraRelinkPanel").hidden = false;
    $("#loraRelinkSearch").value = ""; saveDraft(); editorControls();
    void searchRelink(); $("#loraRelinkSearch").focus();
  }
  async function searchRelink() {
    const current = editor, search = current?.relink;
    if (!search || current.saving) return;
    const version = ++search.version;
    current.latest = null; current.relinkChoice = false; $("#loraLatestPanel").hidden = true;
    $("#loraRelinkResults").replaceChildren();
    $("#loraRelinkPrev").disabled = true; $("#loraRelinkNext").disabled = true;
    $("#loraRelinkStatus").textContent = "正在搜索当前资料库…";
    try {
      const response = await request("library", { query: { category: "", q: $("#loraRelinkSearch").value.trim(), offset: search.offset, limit: 24, refresh: true } });
      if (editor !== current || current.relink !== search || version !== search.version || !sameContext(current.context)) return;
      const result = response.result;
      if (!Array.isArray(result?.items)) throw failure("资料库返回格式不完整。");
      const count = Number(result.total) || 0, size = Number(result.limit) || 24;
      search.offset = Number(result.offset) || 0;
      result.items.filter(item => item.id && item.file).forEach(item => {
        $("#loraRelinkResults").append(button(`${item.name || "未命名"} · ${item.file}`, () => {
          if (editor !== current || current.relink !== search || current.saving) return;
          current.latest = clone(item); current.relinkChoice = true;
          $("#loraLatestPanel pre").textContent = `原草稿记录：\n${JSON.stringify(current.relinkedFrom || current.base, null, 2)}\n\n人工选择的当前记录：\n${JSON.stringify(item, null, 2)}`;
          $("#loraEditReview").textContent = "确认重新关联并保留草稿";
          $("#loraLatestPanel").hidden = false;
          editorStatus("尚未关联或写入。请核对完整路径、ID 和资料；确认后草稿将用于此记录，保存仍需另行授权。不能确认时请取消。");
        }, { "data-lora-relink-file": item.file }));
      });
      search.size = size;
      $("#loraRelinkStatus").textContent = `共 ${count} 个结果 · 第 ${Math.floor(search.offset / size) + 1} 页。请选择并核对，系统不会自动匹配。`;
      $("#loraRelinkPrev").disabled = search.offset === 0;
      $("#loraRelinkNext").disabled = search.offset + size >= count;
    } catch (error) {
      if (editor === current && current.relink === search && search.version === version) $("#loraRelinkStatus").textContent = `搜索失败：${error.message} 草稿保留，请点击“搜索 / 重试”。`;
    }
  }
  function cancelRelink() {
    if (!editor || editor.saving) return;
    editor.relink = null; editor.latest = null; editor.relinkChoice = false;
    $("#loraRelinkPanel").hidden = true; $("#loraLatestPanel").hidden = true;
    saveDraft(); editorControls(); editorStatus("已取消重新关联，原草稿保持不变；保存前仍需读取最新或人工重新关联并复核。");
  }
  function reviewLatest() {
    if (!editor?.latest || editor.saving || !sameContext(editor.context)) return;
    if (editor.relinkChoice && !editor.relinkedFrom) editor.relinkedFrom = clone(editor.base);
    // Values untouched by the user follow the latest record, especially multi-category membership.
    const oldValues = valuesFor(editor.kind, editor.base), latestValues = valuesFor(editor.kind, editor.latest);
    Object.keys(editor.values).forEach(key => { if (stable(editor.values[key]) === stable(oldValues[key])) editor.values[key] = latestValues[key]; });
    const saved = editor; saved.base = saved.latest; saved.needsReview = false; saved.latest = null; saved.draftIdentity = clone(identity); syncState = "ready"; saveDraft();
    const data = { ...saved, values: clone(saved.values) };
    openEditor(data.kind, data.base, data.key);
    editorStatus("已采用最新版本号并保留你的修改。可再次保存。");
  }

  // Static templates contain no library/user strings; records are rendered with textContent.
  const environment = node("p", "当前环境：未选择", "lora-environment"); environment.id = "loraEnvironment";
  const statusRow = node("div", undefined, "lora-status");
  const statusText = node("span", "等待宿主环境信息…"); statusText.id = "loraStatus"; statusText.setAttribute("role", "status"); statusText.setAttribute("aria-live", "polite");
  statusRow.append(statusText, button("重试连接", () => void refresh(true, true), { id: "loraRetry" }));
  page.querySelector(".lora-toolbar").after(environment, statusRow);
  $("#loraFilterPanel").innerHTML = '<div id="loraStorageWarning" class="lora-storage-warning" role="status"></div><div id="loraDrafts" class="lora-drafts"></div><nav id="loraBreadcrumbs" class="lora-breadcrumbs" aria-label="分类层级"></nav><div id="loraResults"></div><div id="loraPagination" class="lora-pagination"><button class="button" type="button" id="loraPrev">上一页</button><span id="loraPageInfo"></span><button class="button" type="button" id="loraNext">下一页</button></div>';
  $("#loraCategoryDialog").classList.add("lora-dialog");
  const parentLabel = node("label", "父分类", "lora-field");
  const parentSelect = node("select"); parentSelect.id = "loraCategoryParent"; parentLabel.append(parentSelect);
  $("#loraCategoryForm").querySelector(".lora-category-actions").before(parentLabel);
  $("#loraCategorySubtitle").textContent = "LoRA 分类";
  $("#loraCategoryName").maxLength = 128;
  const categoryLatest = node("div");
  categoryLatest.innerHTML = '<button class="button" type="button" id="loraCategoryLatest">读取最新，保留草稿</button><section id="loraCategoryLatestPanel" class="lora-latest" hidden><h3>最新分类资料</h3><pre></pre><button class="button" type="button" id="loraCategoryReview">已复核最新资料，保留草稿</button></section>';
  parentLabel.after(categoryLatest);
  const dialogs = node("div");
  dialogs.innerHTML = `<dialog id="loraEditDialog" class="lora-dialog" aria-labelledby="loraEditTitle"><form id="loraEditForm"><h2 id="loraEditTitle">编辑 LoRA 资料</h2><div class="lora-form-fields"><label class="lora-field">本地权重文件<input id="loraEditFile" readonly></label><label class="lora-field">显示名称<input id="loraEditName" required maxlength="256"></label><label class="lora-field">触发词<textarea id="loraEditTrigger" rows="3" maxlength="32000"></textarea></label><label class="lora-field">备注<textarea id="loraEditNotes" rows="4" maxlength="32000"></textarea></label><fieldset><legend>分类（支持多选；不修改时保留原归属）</legend><div id="loraEditCategories" class="lora-checks"></div></fieldset><div class="lora-cover-row"><div class="lora-cover-box"><span id="loraEditCoverEmpty">无封面</span><img id="loraEditCoverPreview" alt="LoRA 封面预览" hidden></div><div class="lora-cover-actions"><input id="loraEditCoverInput" type="file" accept="image/*" hidden><button class="button" type="button" id="loraEditCoverUpload">上传或更换封面</button><button class="button" type="button" id="loraEditCoverRemove">移除封面</button></div></div></div><p id="loraEditStatus" role="status" aria-live="polite"></p><button class="button" type="button" id="loraEditLatest">读取最新，保留草稿</button><section id="loraLatestPanel" class="lora-latest" hidden><h3>最新 LoRA 资料</h3><pre></pre><button class="button" type="button" id="loraEditReview">已复核最新资料，保留草稿</button></section><div class="lora-dialog-actions"><button class="button" type="button" id="loraEditDiscard">丢弃此草稿</button><button class="button" type="button" id="loraEditCancel">关闭并保留草稿</button><button class="button primary" type="submit" id="loraEditSave">保存资料</button></div></form></dialog><dialog id="loraConfirmDialog" class="lora-dialog" aria-labelledby="loraConfirmTitle"><h2 id="loraConfirmTitle">是否删除</h2><p id="loraConfirmCopy" class="lora-confirm-copy"></p><div class="lora-dialog-actions"><button class="button" type="button" id="loraConfirmCancel">取消</button><button class="button primary" type="button" id="loraConfirmSave">确认删除</button></div></dialog>`;
  document.body.append(dialogs);
  const categoryDelete = button("删除分类", askDelete, { id: "loraCategoryDelete" });
  const loraDelete = button("删除 LoRA", askDelete, { id: "loraEditDelete" });
  for (const element of [categoryDelete, loraDelete]) { element.classList.add("danger"); element.hidden = true; }
  $("#loraCategoryCancel").parentElement.prepend(categoryDelete);
  $("#loraEditCancel").parentElement.prepend(loraDelete);
  const savedEdits = node("details"); savedEdits.id = "loraSavedEdits"; savedEdits.hidden = true;
  const savedEditList = node("div"); savedEditList.id = "loraSavedEditList";
  savedEdits.append(node("summary", "本机未完成编辑"), savedEditList);
  $("#loraEditForm .lora-form-fields").after(savedEdits);
  $("#loraEditLatest").insertAdjacentHTML("afterend", `<button class="button" type="button" id="loraRelinkOpen">人工重新关联当前记录</button><section id="loraRelinkPanel" class="lora-latest" hidden><h3>人工查找当前记录</h3><p>文件移动后 ID 会随路径变化，列表不提供持久迁移标识。请搜索整个资料库，核对路径与资料后明确关联；不会自动覆盖或提交。</p><label class="lora-field">搜索当前记录<input id="loraRelinkSearch" maxlength="200" type="search"></label><button class="button" type="button" id="loraRelinkRun">搜索 / 重试</button><p id="loraRelinkStatus" role="status" aria-live="polite"></p><div id="loraRelinkResults" class="lora-relink-results"></div><div class="lora-dialog-actions"><button class="button" type="button" id="loraRelinkPrev">上一页</button><button class="button" type="button" id="loraRelinkNext">下一页</button><button class="button" type="button" id="loraRelinkCancel">取消重新关联</button></div></section>`);
  $("#loraRelinkOpen").addEventListener("click", openRelink);
  $("#loraRelinkRun").addEventListener("click", () => { if (editor?.relink) { editor.relink.offset = 0; void searchRelink(); } });
  $("#loraRelinkSearch").addEventListener("input", () => { if (editor?.relink) { editor.relink.offset = 0; void searchRelink(); } });
  $("#loraRelinkSearch").addEventListener("keydown", event => { if (event.key === "Enter") { event.preventDefault(); $("#loraRelinkRun").click(); } });
  for (const [id, direction] of [["#loraRelinkPrev", -1], ["#loraRelinkNext", 1]]) $(id).addEventListener("click", () => {
    if (editor?.relink) { editor.relink.offset = Math.max(0, editor.relink.offset + direction * (editor.relink.size || 24)); void searchRelink(); }
  });
  $("#loraRelinkCancel").addEventListener("click", cancelRelink);
  $("#loraEditLatest").after(button("重试连接", () => void refresh(true, true), { id: "loraEditRetry" }));
  $("#loraCategoryLatest").after(button("重试连接", () => void refresh(true, true), { id: "loraCategoryRetry" }));
  $("#createLoraCategory").addEventListener("click", () => {
    const parent = filter === "categories" ? categoryId || null : null;
    // The draft strip is hidden. Reopening Create resumes the newest unsaved
    // category at this location; existing category edits still restore by ID.
    const keys = new Set([...draftMemory.keys()].filter(k => k.startsWith(draftRoot())));
    try { for (let i = 0; i < localStorage.length; i++) { const key = localStorage.key(i); if (key?.startsWith(draftRoot())) keys.add(key); } } catch { /* storageGet reports unreadable drafts. */ }
    const saved = [...keys].map(key => ({ key, draft: storageGet(key) })).filter(({ draft }) =>
      draft?.kind === "category" && draft.base.revision === 0 &&
      (draft.values.parent || null) === parent && !categories.some(c => c.id === draft.base.id)
    ).sort((a, b) => b.draft.updatedAt - a.draft.updatedAt)[0];
    if (saved) openEditor("category", saved.draft.base, saved.key);
    else openEditor("category", { name: "", scope: "lora", parent, cover: null, revision: 0 });
  });
  ["All", "Uncategorized", "Categories"].forEach((name, i) => $("#loraFilter" + name).addEventListener("click", () => selectFilter(["all", "uncategorized", "categories"][i])));
  $("#loraFilters").addEventListener("keydown", event => {
    if (!["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return;
    const tabs = [...$("#loraFilters").querySelectorAll("[role=tab]")], index = tabs.indexOf(event.target);
    if (index < 0) return; event.preventDefault();
    const next = event.key === "Home" ? 0 : event.key === "End" ? tabs.length - 1 : (index + (event.key === "ArrowRight" ? 1 : -1) + tabs.length) % tabs.length;
    tabs[next].click(); tabs[next].focus();
  });
  $("#loraSearch").maxLength = 200;
  $("#loraSearch").addEventListener("input", () => { clearTimeout(searchTimer); queryVersion++; offset = 0; searchTimer = setTimeout(runRead, 250); });
  $("#loraPrev").addEventListener("click", () => { offset = Math.max(0, offset - limit); runRead(); });
  $("#loraNext").addEventListener("click", () => { offset += limit; runRead(); });
  for (const [id, key] of [["loraCategoryName", "name"], ["loraCategoryParent", "parent"], ["loraEditName", "name"], ["loraEditNotes", "notes"], ["loraEditTrigger", "trigger"]]) {
    $("#" + id).addEventListener("input", event => { if (!editor || editor.saving) return; editor.values[key] = event.target.value || (key === "parent" ? null : ""); saveDraft(); });
  }
  [["#loraCoverUpload", "#loraCoverInput"], ["#loraEditCoverUpload", "#loraEditCoverInput"]].forEach(([upload, input]) => {
    $(upload).addEventListener("click", () => $(input).click()); $(input).addEventListener("change", () => void chooseCover($(input)));
  });
  ["#loraCoverRemove", "#loraEditCoverRemove"].forEach(id => $(id).addEventListener("click", clearCover));
  ["#loraEditForm", "#loraCategoryForm"].forEach(id => $(id).addEventListener("submit", event => { event.preventDefault(); saveEditor(); }));
  $("#loraConfirmSave").addEventListener("click", () => { if (confirmAction) void confirmAction(); });
  $("#loraConfirmCancel").addEventListener("click", () => { $("#loraConfirmDialog").close(); confirmAction = null; });
  $("#loraConfirmDialog").addEventListener("cancel", event => { if (editor?.saving) event.preventDefault(); else confirmAction = null; });
  ["#loraCategoryCancel", "#loraEditCancel"].forEach(id => $(id).addEventListener("click", () => { if (!editor?.saving) { closeEditors(); renderDrafts(); } }));
  ["#loraCategoryDialog", "#loraEditDialog"].forEach(id => $(id).addEventListener("cancel", event => { if (editor?.saving) event.preventDefault(); else { saveDraft(); editor = null; renderDrafts(); } }));
  $("#loraEditDiscard").addEventListener("click", () => { if (!editor || editor.saving) return; const key = editor.key; editor = null; removeDraft(key); $("#loraEditDialog").close(); renderDrafts(); });
  ["#loraEditLatest", "#loraCategoryLatest"].forEach(id => $(id).addEventListener("click", () => void readLatest()));
  ["#loraEditReview", "#loraCategoryReview"].forEach(id => $(id).addEventListener("click", reviewLatest));
  window.chrome?.webview?.addEventListener("message", receive);
  new MutationObserver(() => { if (page.classList.contains("active")) void refresh(); }).observe(page, { attributes: true, attributeFilter: ["class"] });
  setInterval(() => { if (page.classList.contains("active") && !document.hidden) void refresh(true); }, 5000);
  document.addEventListener("visibilitychange", () => { if (!document.hidden && page.classList.contains("active")) void refresh(true); });
  window.addEventListener("pagehide", saveDraft);
  window.launcherLora = { request, refresh };
  render();
})();

