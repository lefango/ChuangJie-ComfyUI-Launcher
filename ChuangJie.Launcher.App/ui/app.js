(() => {
  "use strict";

  if (window.launcherNativeWindowFrame) document.documentElement.dataset.windowFrame = "native";

  const $ = (selector, root = document) => root.querySelector(selector);
  const $$ = (selector, root = document) => [...root.querySelectorAll(selector)];
  const groups = {
    home: [["home", "一键启动"], ["versions", "版本管理"]],
    materials: [["materials", "素材管理"]],
    models: [["models", "模型管理器"], ["model-lora", "LoRA管理器"]],
    console: [["console", "控制台"]],
    settings: [["settings", "设置"], ["advanced", "高级选项"]]
  };
  const modelSections = [["models", "主模型"], ["model-clip", "CLIP文本编码器"], ["model-vae", "VAE"]];
  const modelPages = new Set([...modelSections.map(([id]) => id), "model-lora"]);
  const versionSections = [["versions", "内核"], ["plugins", "插件"], ["python", "Python"],
    ["torch", "PyTorch / CUDA"], ["packages", "依赖包"], ["git", "Git"]];
  const versionPages = new Set(versionSections.map(([id]) => id));
  const advancedSections = [["advanced", "高级选项"], ["environment", "环境维护"], ["patches", "补丁管理"]];
  const advancedPages = new Set(advancedSections.map(([id]) => id));
  const components = ["python", "torch", "packages", "git"];
  let state = {};
  let toastTimer;
  let installPercent = 0;
  let progressOperation = "initialization";
  const progressStates = new Map();
  let consoleScrollFrame = 0;
  let pluginRefreshFrame = 0;
  let attentionPending = null;
  let attentionLastCheck = { key: "", at: 0 };
  let attentionAutoNeeded = false;
  let attentionTimer = 0;
  let attentionRequestError = "";

  // Reveal the navigation from the full left edge, even when the pointer
  // leaves the window at that edge before the animation completes.
  const navigationRail = $(".rail");
  document.addEventListener("pointermove", event => {
    if (event.pointerType === "touch") return;
    if (event.clientX <= 28) navigationRail.classList.add("is-open");
    else if (event.clientX > navigationRail.offsetWidth) navigationRail.classList.remove("is-open");
  }, { passive: true });
  document.addEventListener("pointerout", event => {
    if (event.relatedTarget) return;
    const leftEdge = event.clientX <= 0 && event.clientY >= 0 && event.clientY < window.innerHeight;
    if (!leftEdge) navigationRail.classList.remove("is-open");
  });
  window.addEventListener("blur", () => navigationRail.classList.remove("is-open"));

  const home = $("#page-home");
  const homeActions = $(".home-actions", home);
  home.querySelectorAll(".section-heading")[1]?.remove();
  homeActions.classList.add("home-dock");
  homeActions.prepend($(".version-info", home));

  function send(command, payload = {}) {
    const bridge = window.chrome?.webview;
    if (!bridge) {
      toast("此页面需要在创界启动器中运行。");
      return;
    }
    bridge.postMessage({ command, payload });
  }

  function toast(message) {
    const element = $("#toast");
    element.textContent = String(message ?? "");
    element.classList.add("visible");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => element.classList.remove("visible"), 2600);
  }

  function navigate(page) {
    if (page === "plugin-install") page = "plugins";
    if (page === "dependencies") page = "packages";
    if (page === "extensions" || !$("#page-" + page)) page = "home";
    const enteringPlugins = page === "plugins" && !$("#page-plugins.active");
    const advancedPage = advancedPages.has(page);
    const parent = advancedPage ? "settings"
      : versionPages.has(page) ? "home" : modelPages.has(page) ? "models" : page;
    $$(".page").forEach(element => element.classList.toggle("active", element.id === `page-${page}`));
    $(".commands").hidden = page !== "home";
    $$(".rail-btn").forEach(button => button.classList.toggle("active", button.dataset.section === parent));
    const versionPage = versionPages.has(page);
    const modelPage = modelPages.has(page) && page !== "model-lora";
    function tab(id, label, active) {
      const button = document.createElement("button");
      button.className = `tab${active ? " active" : ""}`;
      button.dataset.page = id;
      button.setAttribute("aria-current", active ? "page" : "false");
      button.textContent = label;
      button.addEventListener("click", () => navigate(id));
      return button;
    }
    const activeTopPage = versionPage ? "versions" : advancedPage ? "advanced" : modelPage ? "models" : page;
    $("#tabs").replaceChildren(...(groups[parent] ?? [[page, page]])
      .map(([id, label]) => tab(id, label, id === activeTopPage)));
    const versionTabs = $("#versionTabs");
    versionTabs.hidden = !versionPage && !advancedPage && !modelPage;
    versionTabs.setAttribute("aria-label", modelPage ? "模型管理器分类" : advancedPage ? "高级选项分类" : "版本管理分类");
    versionTabs.replaceChildren(...(versionPage ? versionSections : advancedPage ? advancedSections : modelPage ? modelSections : [])
      .map(([id, label]) => tab(id, label, id === page)));
    if (page === "versions") send("kernel.refresh", { background: true });
    if (enteringPlugins) schedulePluginRefresh();
    if (page === "console") scrollConsoleToBottom();
    if (page === "environment") send("packages.refresh");
    if (components.includes(page)) refreshComponent(page);
    if (["advanced", "packages"].includes(page)) requestAttentionCheck();
  }

  function normalizedPythonPath(path) {
    return String(path ?? "").trim().replace(/\//g, "\\").replace(/\\+$/, "").toLowerCase();
  }

  function attentionKey(snapshot = state) {
    const path = normalizedPythonPath(snapshot?.environment?.pythonPath);
    return snapshot?.currentProfileId && path ? JSON.stringify([snapshot.currentProfileId, path]) : "";
  }

  function attentionMatches(value) {
    return Boolean(value && attentionKey() && value.profileId === state.currentProfileId
      && normalizedPythonPath(value.pythonPath) === normalizedPythonPath(state.environment?.pythonPath));
  }

  function attentionCheckBlocked() {
    return !attentionKey() || Boolean(state.taskBusy) || ["Starting", "Stopping"].includes(state.launchState);
  }

  function resetAttentionRequest() {
    clearTimeout(attentionTimer);
    attentionPending = null;
    attentionRequestError = "";
  }

  function applyAttention(value) {
    if (!attentionMatches(value)) return;
    state.attention = { ...value };
    attentionRequestError = "";
    if (!value.loading) resetAttentionRequest();
    renderAttention();
  }

  function renderAttention() {
    const value = attentionMatches(state.attention) ? state.attention : null;
    const pending = attentionPending?.key === attentionKey() ? attentionPending : null;
    const loading = Boolean(value?.loading || pending);
    const lines = [];
    if (!value) lines.push("SageAttention：未检测。");
    else lines.push(`SageAttention：${value.available ? "可用" : "不可用，需要安装 / 修复"}`);
    if (value?.version) lines.push(`SageAttention 版本：${value.version}`);
    if (value?.tritonVersion) lines.push(`triton-windows 版本：${value.tritonVersion}`);
    if (state.environment?.pythonPath) lines.push(`当前解释器：${state.environment.pythonPath}`);
    if (loading && !attentionRequestError) lines.push(pending?.action === "install" ? "正在安装 / 修复，等待宿主验证结果。" : "正在检测，等待宿主结果。");
    if (value?.message) lines.push(value.message);
    if (value?.error) lines.push(`检测 / 准备失败：${value.error}。可重新检测或安装 / 修复。`);
    if (attentionRequestError) lines.push(attentionRequestError);
    $$('[data-attention-status]').forEach(element => { element.textContent = lines.join("\n"); });
    $$('[data-command="attention.check"]').forEach(button => {
      button.disabled = attentionCheckBlocked() || Boolean(pending) || Boolean(value?.loading && !attentionRequestError);
    });
    $$('[data-command="attention.install"]').forEach(button => { button.disabled = attentionCheckBlocked() || loading || Boolean(state.running); });
  }

  function requestAttentionCheck(manual = false) {
    const key = attentionKey();
    if (!key) return;
    if (attentionCheckBlocked()) { attentionAutoNeeded = true; return; }
    if ((attentionPending?.key === key) || (attentionMatches(state.attention) && state.attention.loading && !attentionRequestError)) {
      attentionAutoNeeded = false;
      return;
    }
    // Both entries share one in-flight check and a short per-environment
    // cooldown. Explicit retries bypass the cooldown, never an active task.
    if (!manual && attentionLastCheck.key === key && Date.now() - attentionLastCheck.at < 1500) {
      attentionAutoNeeded = false;
      return;
    }
    if (!window.chrome?.webview) return;
    attentionAutoNeeded = false;
    attentionRequestError = "";
    attentionLastCheck = { key, at: Date.now() };
    attentionPending = { key, action: "check" };
    clearTimeout(attentionTimer);
    attentionTimer = setTimeout(() => {
      if (attentionPending?.key !== key || attentionPending.action !== "check") return;
      attentionPending = null;
      attentionRequestError = "检测超时，请重新检测。";
      renderAttention();
    }, 30000);
    renderAttention();
    send("attention.check");
  }

  // Native buttons retain Tab/Enter/Space. Arrows/Home/End also move between
  // the two navigation levels without resetting focus when tabs are rebuilt.
  document.addEventListener("keydown", event => {
    const button = event.target.closest("#tabs button, #versionTabs button");
    if (!button || !["ArrowLeft", "ArrowRight", "Home", "End"].includes(event.key)) return;
    const parentId = button.parentElement.id;
    const buttons = $$("button", button.parentElement);
    const index = buttons.indexOf(button);
    const target = event.key === "Home" ? 0 : event.key === "End" ? buttons.length - 1
      : (index + (event.key === "ArrowRight" ? 1 : -1) + buttons.length) % buttons.length;
    event.preventDefault();
    navigate(buttons[target].dataset.page);
    $("#" + parentId + " button[data-page='" + buttons[target].dataset.page + "']")?.focus();
  });

  function scrollConsoleToBottom() {
    if (consoleScrollFrame || !$("#page-console.active") || document.hidden) return;
    consoleScrollFrame = requestAnimationFrame(() => {
      consoleScrollFrame = 0;
      const viewport = $("#page-console.active")?.closest(".page-scroll");
      if (viewport && !document.hidden) viewport.scrollTop = viewport.scrollHeight;
    });
  }

  function schedulePluginRefresh() {
    if (pluginRefreshFrame || document.hidden || !$("#page-plugins.active")) return;
    pluginRefreshFrame = requestAnimationFrame(() => {
      pluginRefreshFrame = 0;
      if (!document.hidden && $("#page-plugins.active")) send("plugins.refresh", { background: true });
    });
  }

  function restoreVisiblePage() {
    schedulePluginRefresh();
    scrollConsoleToBottom();
  }
  document.addEventListener("visibilitychange", restoreVisiblePage);
  window.addEventListener("focus", restoreVisiblePage);
  window.addEventListener("pageshow", event => { if (event.persisted) restoreVisiblePage(); });

  function setTheme(theme) {
    const candidate = String(theme ?? "").trim().toLowerCase();
    const value = candidate === "aurora" || candidate === "nebula" ? candidate : "gold";
    document.documentElement.dataset.theme = value;
    localStorage.setItem("chuangjie-launcher-theme", value);
    const color = $("meta[name=theme-color]");
    if (color) color.content = value === "aurora" ? "#091522" : value === "nebula" ? "#140f20" : "#080808";
    $$('[data-theme]').forEach(button => {
      const selected = button.dataset.theme === value;
      button.classList.toggle("selected", selected);
      button.setAttribute("aria-pressed", String(selected));
    });
  }

  function putText(selector, value) {
    const element = $(selector);
    if (element) element.textContent = value == null || value === "" ? "—" : String(value);
  }

  function prettyDate(value) {
    const text = String(value ?? "");
    const date = new Date(text);
    if (!text || Number.isNaN(date.getTime())) return text;
    const pad = number => String(number).padStart(2, "0");
    return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}:${pad(date.getSeconds())}`;
  }

  function renderVersions(items = []) {
    const body = $("#versionRows");
    if (!body) return;
    body.replaceChildren();
    const stable = items.filter(item => item.kind === "稳定版" && /^v?\d+(\.\d+){1,3}$/.test(item.name ?? ""));
    if (!stable.length) {
      const row = document.createElement("tr");
      const cell = document.createElement("td");
      cell.colSpan = 6;
      cell.className = "empty-row";
      cell.textContent = "尚无缓存的稳定版列表。正在尝试获取；你也可以点击“刷新列表”。";
      row.append(cell); body.append(row); return;
    }
    stable.forEach(item => {
      const row = document.createElement("tr");
      row.classList.toggle("is-current", Boolean(item.isCurrent));
      const shortHash = (item.commitHash ?? "").slice(0, 7);
      const version = item.name.startsWith("v") ? item.name : `v${item.name}`;
      const values = [shortHash, version, item.subject || `ComfyUI ${version}`, prettyDate(item.date), item.isCurrent ? "✓" : ""];
      values.forEach((value, index) => {
        const cell = document.createElement("td");
        cell.textContent = value;
        if (index === 0) cell.className = "version-id";
        if (index === 1) cell.className = "version-col";
        if (index === 3) cell.className = "date-col";
        if (index === 4) {
          cell.className = "current-col";
          const check = document.createElement("span");
          check.className = "current-check";
          check.setAttribute("role", "checkbox");
          check.setAttribute("aria-checked", String(Boolean(item.isCurrent)));
          check.setAttribute("aria-label", "当前版本");
          const icon = document.createElementNS("http://www.w3.org/2000/svg", "svg");
          icon.setAttribute("viewBox", "0 0 16 16");
          const path = document.createElementNS("http://www.w3.org/2000/svg", "path");
          path.setAttribute("d", "m3 8 3.3 3.3L13 4.8"); icon.append(path); check.append(icon);
          cell.replaceChildren(check);
        }
        row.append(cell);
      });
      const action = document.createElement("td");
      action.className = "action-col";
      const button = document.createElement("button");
      button.className = "button switch-version";
      button.textContent = item.isCurrent ? "当前" : "切换";
      button.disabled = Boolean(item.isCurrent);
      button.dataset.command = "kernel.switch";
      button.dataset.revision = item.name;
      action.append(button); row.append(action); body.append(row);
    });
    const current = stable.find(item => item.isCurrent);
    putText("#kernelSummary", current ? `版本历史 · 当前启用 ${current.name}` : "版本历史 · 当前版本读取中");
  }

  function renderPlugins(items = []) {
    const body = $("#pluginRows");
    if (!body) return;
    body.replaceChildren();
    const requiredName = state.requiredPluginName ?? "ComfyUI-ChuangJie";
    const sorted = [...items].sort((a, b) => {
      const ar = (a.displayName ?? a.name).toLowerCase() === requiredName.toLowerCase() ? 0 : 1;
      const br = (b.displayName ?? b.name).toLowerCase() === requiredName.toLowerCase() ? 0 : 1;
      return ar - br || (a.displayName ?? a.name).localeCompare(b.displayName ?? b.name);
    });
    if (!sorted.length) {
      const row = document.createElement("tr"), cell = document.createElement("td");
      cell.colSpan = 5; cell.className = "empty-row";
      cell.textContent = state.environment ? "当前环境还没有已安装插件。" : "请先添加 ComfyUI 环境。";
      row.append(cell); body.append(row); return;
    }
    sorted.forEach(plugin => {
      const required = (plugin.displayName ?? plugin.name).toLowerCase() === requiredName.toLowerCase();
      const row = document.createElement("tr");
      row.dataset.plugin = plugin.name;
      const enabledCell = document.createElement("td"), checkbox = document.createElement("input");
      enabledCell.className = "enable-col"; checkbox.className = "plugin-check";
      checkbox.type = "checkbox"; checkbox.checked = required || Boolean(plugin.enabled); checkbox.disabled = required; checkbox.setAttribute("aria-label", `启用 ${plugin.displayName ?? plugin.name}`);
      if (required) checkbox.title = "启动器必需组件，默认启用并由启动器自动更新到最新版";
      checkbox.dataset.pluginAction = "toggle"; checkbox.dataset.plugin = plugin.name; enabledCell.append(checkbox);
      const nameCell = document.createElement("td"), name = document.createElement("span");
      nameCell.className = "name-col"; name.className = "plugin-name";
      name.textContent = plugin.displayName ?? plugin.name;
      if (required) {
        const badge = document.createElement("small"); badge.className = "required-badge"; badge.textContent = "启动器必需";
        nameCell.append(name, badge);
      } else nameCell.append(name);
      const remote = document.createElement("td"), remoteText = document.createElement("span");
      remote.className = "url-col"; remoteText.className = "plugin-url";
      remoteText.textContent = plugin.displayRemote ?? plugin.remote ?? "—"; remote.append(remoteText);
      const date = document.createElement("td"); date.className = "date-col"; date.textContent = plugin.updatedAt ?? "未知";
      const actions = document.createElement("td");
      actions.className = "actions-col";
      const actionGroup = document.createElement("div"); actionGroup.className = "plugin-actions"; actions.append(actionGroup);
      if (!required) {
        const update = document.createElement("button"); update.className = "button"; update.textContent = "更新";
        update.dataset.command = "plugins.update"; update.dataset.plugin = plugin.name; actionGroup.append(update);
        if (plugin.isGit) {
          const change = document.createElement("button"); change.className = "button"; change.textContent = "切换版本";
          change.dataset.command = "plugins.switch"; change.dataset.plugin = plugin.name; actionGroup.append(change);
        }
        const remove = document.createElement("button"); remove.className = "button"; remove.textContent = "卸载";
        remove.dataset.command = "plugins.uninstall"; remove.dataset.plugin = plugin.name; actionGroup.append(remove);
      }
      row.append(enabledCell, nameCell, remote, date, actions); body.append(row);
    });
  }

  function renderPackages(items = []) {
    const body = $("#packageRows");
    if (!body) return;
    body.replaceChildren();
    const search = $("#packageSearch")?.value.trim().toLowerCase() ?? "";
    const filtered = items.filter(item => !search || item.name.toLowerCase().includes(search));
    if (!filtered.length) {
      const row = document.createElement("tr"), cell = document.createElement("td");
      cell.colSpan = 3; cell.className = "empty-row"; cell.textContent = "没有匹配的软件包。"; row.append(cell); body.append(row); return;
    }
    filtered.forEach(item => {
      const row = document.createElement("tr");
      for (const value of [item.name, item.version]) { const cell = document.createElement("td"); cell.textContent = value; row.append(cell); }
      const action = document.createElement("td"), button = document.createElement("button");
      button.className = "button"; button.textContent = "卸载"; button.dataset.command = "packages.uninstall"; button.dataset.package = item.name;
      button.disabled = isEnvironmentTool(item.name);
      action.append(button); row.append(action); body.append(row);
    });
  }

  function componentBlocked() {
    return !state.currentProfileId || !state.environment || Boolean(state.taskBusy) || Boolean(state.running)
      || ["Starting", "Stopping"].includes(state.launchState);
  }

  function componentReady(component, requireCatalog = true) {
    const page = state.componentPages?.[component];
    return !componentBlocked() && Boolean(page?.detection && timestamp(page.detectedAt))
      && !page.loading && (!requireCatalog || page.hasCatalog === true);
  }

  function refreshComponent(component) {
    if (!components.includes(component) || !state.currentProfileId || !state.environment) return;
    state.componentPages ??= {};
    const page = state.componentPages[component];
    if (!page) state.componentPages[component] = { component, loading: true, hasCatalog: false };
    renderComponent(component);
    send("components.refresh", { component, background: true });
  }

  function timestamp(value) {
    return Date.parse(value ?? "") || 0;
  }

  function mergeComponentPages(pages, replace = false) {
    const previous = replace ? {} : state.componentPages ?? {};
    const merged = replace ? {} : { ...previous };
    for (const component of components) {
      let incoming = pages?.[component];
      if (!incoming || typeof incoming !== "object" || (incoming.component && incoming.component !== component)) continue;
      if (!Array.isArray(incoming.options)) incoming = { ...incoming, options: [], hasCatalog: false,
        error: incoming.error || "版本目录数据无效，请刷新 / 重试" };
      const old = previous[component];
      if (!old || incoming.key !== old.key) {
        merged[component] = { ...incoming, options: Array.isArray(incoming.options) ? incoming.options : [] };
        continue;
      }
      // Detection and catalog have independent lifetimes. Never turn a failed
      // catalog request into a successful empty catalog or lose good detection.
      const page = { ...old, ...incoming };
      const olderDetection = timestamp(incoming.detectedAt) < timestamp(old.detectedAt);
      const olderCatalog = timestamp(incoming.catalogAt) < timestamp(old.catalogAt);
      if (incoming.detectedAt && incoming.catalogAt && olderDetection && olderCatalog) continue;
      if (olderDetection || (!incoming.detection && !incoming.detectedAt)) {
        page.detection = old.detection;
        page.detectedAt = old.detectedAt;
      }
      if (olderCatalog || (!incoming.hasCatalog && !(incoming.options ?? []).length)) {
        page.options = old.options;
        page.catalogAt = old.catalogAt;
      }
      // hasCatalog=false is authoritative: retained rows are display-only
      // after compatibility changes, even if their catalog timestamp is newer.
      if (incoming.hasCatalog !== false && olderCatalog) {
        page.hasCatalog = old.hasCatalog;
        page.catalogCompatibility = old.catalogCompatibility;
      }
      merged[component] = page;
    }
    state.componentPages = merged;
  }

  function detectionRows(component, detection) {
    const rows = component === "python" ? [
      ["Python 版本", detection.pythonVersion], ["实际解释器", detection.pythonPath],
      ["基础解释器", detection.basePythonPath], ["虚拟环境", detection.isVenv ? "是" : "否"],
      ["兼容标签 / 平台", [detection.pythonTag, detection.platform].filter(Boolean).join(" / ")]
    ] : component === "git" ? [
      ["Git 版本", detection.gitVersion], ["实际 Git 路径", detection.gitPath]
    ] : component === "torch" ? [
      ["实际解释器", detection.pythonPath], ["PyTorch", detection.torchVersion],
      ["torchvision", detection.torchVisionVersion], ["torchaudio", detection.torchAudioVersion],
      ["配套 CUDA 运行时", detection.cudaRuntime || "未检测到 CUDA 运行时"],
      ["CUDA 可用", detection.cudaAvailable ? "是" : "否"],
      ["系统 CUDA Toolkit", detection.toolkitVersion || "未检测到"],
      ["显卡驱动", detection.driverVersion || "未检测到"],
      ["显卡", (detection.gpuNames ?? []).join(" / ") || "未检测到"],
      ["GPU 计算能力", (detection.gpuComputeCapabilities ?? []).join(" / ") || "未检测到"],
      ["驱动支持 CUDA", detection.driverCuda || "未检测到"]
    ] : [["实际解释器", detection.pythonPath], ["Python 版本", detection.pythonVersion],
      ["已安装包", String((detection.packages ?? []).length)]];
    return rows;
  }

  function isCurrentComponent(component, option, page) {
    const actual = page?.detection;
    if (!actual || !timestamp(page.detectedAt)) return false;
    // Do not compare just the release number: local build suffixes (e.g.
    // +cpu/+cu124), all three companion packages and the CUDA runtime matter.
    const exact = (left, right) => Boolean(left && right) && String(left).trim() === String(right).trim();
    if (component === "python") return exact(option.version, actual.pythonVersion);
    if (component === "git") return exact(option.version, actual.gitVersion);
    if (component !== "torch" || !Array.isArray(option.packages) || !exact(option.version, actual.torchVersion)) return false;
    const pinned = new Map(option.packages.map(value => String(value).split("==")));
    if (pinned.size !== 3 || !exact(pinned.get("torch"), actual.torchVersion)
      || !exact(pinned.get("torchvision"), actual.torchVisionVersion)
      || !exact(pinned.get("torchaudio"), actual.torchAudioVersion)) return false;
    return option.cuda === "cpu" ? !actual.cudaRuntime : exact(option.cuda, actual.cudaRuntime);
  }

  function renderComponent(component) {
    const section = $("#page-" + component);
    if (!section) return;
    const page = state.componentPages?.[component];
    const detected = Boolean(page?.detection && timestamp(page.detectedAt));
    const messages = [];
    if (!state.environment) messages.push("请先选择或添加 ComfyUI 环境。");
    else if (!page) messages.push("正在加载环境检测与版本目录。");
    if (page?.loading) messages.push("正在加载 / 后台更新；已有缓存继续显示。");
    if (detected) messages.push(`最近检测（缓存） ${prettyDate(page.detectedAt)}`);
    else if (state.environment) messages.push("检测尚未完成，不能作为当前安装状态。");
    if (page?.catalogAt) messages.push(`版本目录缓存 ${prettyDate(page.catalogAt)}`);
    if (page && !page.hasCatalog && (page.options ?? []).length)
      messages.push("兼容条件已变化或目录未验证；历史选项仅供查看，请刷新后再安装。");
    if (page?.error) messages.push(`加载失败：${page.error}。保留有效缓存，请点击刷新 / 重试。`);
    if (detected && page.detection.warnings?.length) messages.push(...page.detection.warnings);
    putText("#" + component + "Status", messages.join("\n") || "等待环境信息，请刷新 / 重试。");
    const detection = $("#" + component + "Detection");
    detection.replaceChildren();
    if (detected) for (const [label, value] of detectionRows(component, page.detection)) {
      const term = document.createElement("dt"), description = document.createElement("dd");
      term.textContent = label; description.textContent = value || "未检测到";
      detection.append(term, description);
    }
    const body = $("#" + component + "Rows");
    body.replaceChildren();
    const search = $("#componentPackageSearch")?.value.trim().toLowerCase() ?? "";
    const all = component === "packages" ? (detected ? page.detection.packages ?? [] : []) : page?.options ?? [];
    const items = component === "packages" ? all.filter(item => `${item.name} ${item.version}`.toLowerCase().includes(search)) : all;
    if (!items.length) {
      const row = document.createElement("tr"), cell = document.createElement("td");
      cell.colSpan = component === "packages" ? 3 : 4; cell.className = "component-empty";
      cell.textContent = !state.environment ? "请先选择或添加环境。"
        : component === "packages" && detected ? (search ? "没有匹配的软件包。" : "成功读取，当前环境没有已安装软件包。")
        : page?.hasCatalog ? "无适用版本。"
        : page?.error ? "获取失败，请点击刷新 / 重试。"
        : "正在加载检测与可用版本。";
      row.append(cell); body.append(row);
    }
    for (const item of items) {
      const row = document.createElement("tr");
      const current = isCurrentComponent(component, item, page);
      row.classList.toggle("is-current", current);
      const values = component === "packages" ? [item.name, item.version] : [item.version, [item.detail, item.source].filter(Boolean).join("\n")];
      for (const value of values) {
        const cell = document.createElement("td"); cell.textContent = value ?? "—"; row.append(cell);
      }
      const actions = document.createElement("td");
      if (component === "packages") {
        if (isTorchPackage(item.name)) {
          const button = document.createElement("button"); button.className = "button";
          button.textContent = "管理配套组合"; button.dataset.navigate = "torch"; actions.append(button);
        } else if (isEnvironmentTool(item.name)) {
          const label = document.createElement("span"); label.textContent = "环境管理工具（保护）"; actions.append(label);
        } else for (const [action, label] of [["update", "更新"], ["uninstall", "卸载"]]) {
          const button = document.createElement("button"); button.className = "button"; button.textContent = label;
          Object.assign(button.dataset, { command: "components.package", action, package: item.name });
          button.disabled = !componentReady(component); actions.append(button);
        }
      } else {
        const marker = document.createElement("td");
        marker.className = "current-col";
        marker.textContent = current ? "当前" : "—";
        marker.setAttribute("aria-label", current ? "当前已安装版本" : "非当前版本");
        row.append(marker);
        const button = document.createElement("button"); button.className = "button";
        button.textContent = current ? "当前" : "安装 / 切换";
        Object.assign(button.dataset, { command: "components.install", component, id: item.id ?? "" });
        button.disabled = current || !componentReady(component) || !item.id;
        actions.append(button);
      }
      row.append(actions); body.append(row);
    }
    const refresh = $('[data-command="components.refresh"]', section);
    refresh.disabled = !state.environment || !state.currentProfileId;
    $('[data-command="components.rollback"]', section).disabled = componentBlocked() || state.canRollbackComponents !== true;
    if (component === "packages") updatePackageInstallControl();
  }

  function renderComponents() {
    components.forEach(renderComponent);
  }

  function packageName(value) {
    return String(value ?? "").trim().split(/[=<>!~\[;\s]/, 1)[0].toLowerCase().replace(/[-_.]+/g, "-");
  }

  function isTorchPackage(value) {
    return ["torch", "torchvision", "torchaudio"].includes(packageName(value));
  }

  function isEnvironmentTool(value) {
    return ["pip", "setuptools", "wheel", "distribute", "ensurepip", "virtualenv"].includes(packageName(value));
  }

  function updatePackageInstallControl() {
    const value = $("#componentPackageName")?.value.trim() ?? "";
    const button = $('#componentPackageForm [data-action="install"]');
    if (button) button.disabled = !componentReady("packages") || !value || isEnvironmentTool(value);
  }

  function runComponentPackage(action, value) {
    if (isEnvironmentTool(value)) { toast("环境管理工具受到保护，不能从依赖页修改。"); return; }
    if (isTorchPackage(value)) {
      navigate("torch"); toast("torch、torchvision、torchaudio 需要按配套组合管理。"); return;
    }
    if (!componentReady("packages")) { toast("请等待当前环境检测与兼容目录加载完成。"); return; }
    if (!/^[A-Za-z0-9][A-Za-z0-9._-]*(?:==[A-Za-z0-9][A-Za-z0-9.!+_-]*)?$/.test(value)
      || !["install", "update", "uninstall"].includes(action)) {
      toast("请输入单个包名或 name==version，不支持命令参数。"); return;
    }
    send("components.package", { action, package: value });
  }

  function renderExtensions(items = []) {
    const target = $("#extensionRows");
    if (!target) return;
    target.replaceChildren();
    if (!items.length) {
      const card = document.createElement("article"); card.className = "content-card";
      const text = document.createElement("p"); text.textContent = "尚未安装启动器扩展。"; card.append(text); target.append(card); return;
    }
    items.forEach(extension => {
      const card = document.createElement("article"); card.className = "content-card";
      const heading = document.createElement("h2"); heading.textContent = extension.title; card.append(heading);
      const description = document.createElement("p"); description.textContent = extension.description; card.append(description);
      (extension.commands ?? []).forEach(command => {
        const button = document.createElement("button"); button.className = "button"; button.textContent = command.title;
        button.dataset.command = "extensions.execute"; button.dataset.commandId = command.id; card.append(button);
      });
      target.append(card);
    });
  }

  function renderDiagnostics(items = []) {
    const target = $("#environmentSummary");
    if (!target) return;
    target.replaceChildren();
    items.forEach(item => {
      const row = document.createElement("p");
      row.textContent = `${item.passed ? "✓" : "!"} ${item.name}：${item.detail}`;
      target.append(row);
    });
  }

  function applyLaunchControls() {
    const busy = ["Starting", "Stopping"].includes(state.launchState);
    const startDisabled = busy || Boolean(state.taskBusy) || Boolean(state.running) || !state.environment;
    $("#startButton").disabled = startDisabled;
    $("#homeStart").disabled = startDisabled;
    $("#stopButton").disabled = !state.running && !busy;
    const profileSelect = $("#profileSelect");
    if (profileSelect) profileSelect.disabled = busy || Boolean(state.taskBusy) || Boolean(state.running) || !(state.profiles ?? []).length;
    renderComponents();
    renderAttention();
  }

  function renderSnapshot(next) {
    const previous = state;
    const changedAttention = attentionKey(previous) !== attentionKey(next);
    const changedEnvironment = previous.currentProfileId !== next?.currentProfileId
      || ["comfyPath", "pythonPath", "gitPath"].some(key => previous.environment?.[key] !== next?.environment?.[key]);
    state = { ...next, componentPages: changedEnvironment ? {} : previous.componentPages ?? {},
      attention: changedAttention ? null : previous.attention };
    if (changedAttention) {
      resetAttentionRequest();
      attentionLastCheck = { key: "", at: 0 };
      attentionAutoNeeded = Boolean(attentionKey());
    }
    applyAttention(next?.attention);
    // A profile snapshot is authoritative, including an empty cache. No data
    // from a different profile survives the replacement.
    mergeComponentPages(next?.componentPages, changedEnvironment);
    setTheme(state.theme);
    putText("#appVersion", state.appVersion);
    putText("#settingsLauncherVersion", state.appVersion);
    putText("#homeLauncherVersion", state.appVersion);
    putText("#homeEnvironmentPath", state.environment?.comfyPath);
    putText("#homeProductName", "ComfyUI");
    putText("#statusText", state.status ?? "未运行");
    $("#statusDot")?.classList.toggle("off", !state.running);
    applyLaunchControls();
    const updateSmall = $("#page-settings .settings-row .settings-row-copy small");
    if (updateSmall) updateSmall.textContent = `当前版本 ${state.appVersion} · 每次启动自动检查并安装最新版`;
    applyLauncherUpdate(state.launcherUpdate);
    const profileSelect = $("#profileSelect");
    if (profileSelect) {
      profileSelect.replaceChildren();
      (state.profiles ?? []).forEach(profile => {
        const option = document.createElement("option"); option.value = profile.id; option.textContent = profile.name;
        option.selected = profile.id === state.currentProfileId; profileSelect.append(option);
      });
      applyLaunchControls();
    }
    for (const [id, key] of [["profileComfyPath", "comfyPath"], ["profilePythonPath", "pythonPath"], ["profileGitPath", "gitPath"]])
      if ($("#" + id)) $("#" + id).value = state.environment?.[key] ?? "";
    for (const [id, value] of [["browserPath", state.settings?.browserPath], ["proxyAddress", state.settings?.network?.proxyAddress], ["pipIndexUrl", state.settings?.network?.pipIndexUrl]])
      if ($("#" + id) && document.activeElement !== $("#" + id)) $("#" + id).value = value ?? "";
    $$('[data-setting]').forEach(field => {
      const name = field.dataset.setting;
      const value = state.launch?.[name];
      if (value != null && document.activeElement !== field) field.value = Array.isArray(value) ? value.join("\n") : String(value);
    });
    $$('[data-setting-toggle]').forEach(button => {
      const value = Boolean(state.launch?.[button.dataset.settingToggle]);
      button.classList.toggle("selected", value); button.setAttribute("aria-pressed", String(value));
    });
    $$('[data-toggle="autoOpenBrowser"]').forEach(button => {
      const value = Boolean(state.settings?.autoOpenBrowser);
      button.classList.toggle("selected", value); button.textContent = value ? "开启" : "关闭"; button.setAttribute("aria-pressed", String(value));
    });
    renderVersions(state.versions);
    renderPlugins(state.plugins);
    renderPackages(state.packages);
    renderDiagnostics(state.diagnostics);
    renderExtensions(state.extensions);
    const consoleOutput = $("#consoleOutput");
    if (consoleOutput) consoleOutput.textContent = (state.logs ?? []).join("\n");
    scrollConsoleToBottom();
    if (changedEnvironment && state.environment) components.forEach(refreshComponent);
    if (attentionAutoNeeded) requestAttentionCheck();
  }

  function payloadFor(button) {
    const data = button.dataset;
    const payload = {};
    if (data.folder) payload.folder = data.folder;
    if (data.revision) payload.revision = data.revision;
    if (data.plugin) payload.plugin = data.plugin;
    if (data.package) payload.package = data.package;
    if (data.commandId) payload.commandId = data.commandId;
    if (button.dataset.command === "environment.create") Object.assign(payload, {
      name: $("#newProfileName")?.value ?? "", path: $("#newProfilePath")?.value ?? "",
      python: $("#seedPython")?.value ?? "", git: $("#gitPath")?.value ?? "git",
      repository: $("#comfyRepository")?.value ?? ""
    });
    if (button.dataset.command === "environment.save") Object.assign(payload, {
      rootPath: state.environment?.rootPath ?? "", comfyPath: $("#profileComfyPath")?.value ?? "",
      pythonPath: $("#profilePythonPath")?.value ?? "", gitPath: $("#profileGitPath")?.value ?? ""
    });
    if (button.dataset.command === "packages.install") payload.package = $("#packageName")?.value.trim() ?? "";
    if (button.dataset.command === "packages.installTorch") Object.assign(payload, { indexUrl: $("#torchIndex")?.value ?? "", version: $("#torchVersion")?.value.trim() ?? "" });
    if (button.dataset.command === "plugins.install") payload.repository = $("#pluginUrl")?.value.trim() ?? "";
    if (button.dataset.command === "plugins.confirmSwitch") payload.revision = $("#pluginVersionChoice")?.value ?? "";
    if (button.dataset.command === "plugins.cancelSwitch") payload.plugin = state.switchingPlugin ?? "";
    if (button.dataset.command === "progress.cancel") payload.operation = progressOperation;
    return payload;
  }

  function runCommand(button) {
    const command = button.dataset.command;
    if (!command || button.disabled) return;
    if (command === "attention.check") { requestAttentionCheck(true); return; }
    if (command === "attention.install") {
      if (attentionCheckBlocked() || state.running || attentionPending || state.attention?.loading) return;
      if (!window.chrome?.webview) return;
      attentionPending = { key: attentionKey(), action: "install" };
      attentionRequestError = "";
      renderAttention();
      send(command); return;
    }
    if (command === "components.refresh") { refreshComponent(button.dataset.component); return; }
    if (command === "components.install") {
      const component = button.dataset.component;
      const page = state.componentPages?.[component];
      const option = (page?.options ?? []).find(item => item.id === button.dataset.id);
      if (!componentReady(component) || !option || isCurrentComponent(component, option, page)) return;
      send(command, { component, id: button.dataset.id }); return;
    }
    if (command === "components.rollback") {
      if (!componentBlocked() && state.canRollbackComponents === true) send(command, {});
      return;
    }
    if (command === "components.package") {
      runComponentPackage(button.dataset.action, button.dataset.package ?? $("#componentPackageName").value.trim()); return;
    }
    // Keep the legacy environment maintenance controls, but route all torch
    // changes through the compatible combination manager.
    if (command === "packages.installTorch") { navigate("torch"); return; }
    if (["packages.install", "packages.uninstall"].includes(command)) {
      const value = payloadFor(button).package || $("#packageName")?.value.trim() || "";
      if (isTorchPackage(value)) { navigate("torch"); toast("请在 PyTorch / CUDA 页管理配套组合。"); return; }
    }
    send(command, payloadFor(button));
  }

  // InitializationProgressTracker supplies these labels. Never render arbitrary download metadata.
  const installStages = new Set([
    "准备 Python", "安装 Python", "准备 Git", "配置 Git", "准备 ComfyUI 内核", "创建独立运行环境",
    "下载并安装 PyTorch", "下载并安装 ComfyUI 依赖", "验证依赖与版本", "执行环境健康检查"
  ]);

  function applyProgress(sample) {
    const { detail, percent, bytesPerSecond, remainingSeconds, operation = "initialization", version, title, cancellable = true } = sample;
    const updating = operation !== "initialization";
    installPercent = progressStates.get(operation)?.percent ?? 0;
    progressOperation = operation;
    if (Number.isFinite(percent)) {
      installPercent = updating ? Math.min(100, Math.max(0, Math.floor(percent)))
        : Math.max(installPercent, Math.min(100, Math.floor(percent)));
    }
    progressStates.delete(operation);
    progressStates.set(operation, { ...sample, percent: updating && !Number.isFinite(percent) ? null : installPercent });
    const speed = Number.isFinite(bytesPerSecond) && bytesPerSecond >= 0
      ? `${(bytesPerSecond / 1048576).toFixed(1)} MiB/s` : "—";
    let eta = "计算中";
    if (Number.isFinite(remainingSeconds) && remainingSeconds >= 0) {
      eta = remainingSeconds < 60 ? `${Math.ceil(remainingSeconds)}秒` : `${Math.ceil(remainingSeconds / 60)}分`;
    }
    const stage = updating ? String(detail ?? "正在处理").slice(0, 120)
      : installStages.has(detail) ? detail : "正在初始化环境";
    putText("#dependencyName", operation === "launcherUpdate" ? `启动器更新 ${version ?? ""}`.trim()
      : operation === "pluginUpdate" ? title ?? "插件更新" : updating ? title ?? "环境组件管理" : "ComfyUI 首次初始化");
    putText("#dependencyDetail", !updating && installPercent === 100 ? "初始化完成" : stage);
    const indeterminate = updating && !Number.isFinite(percent);
    $("#dependencyFill").style.width = indeterminate ? "35%" : `${installPercent}%`;
    $("#dependencyFill").classList.toggle("indeterminate", indeterminate);
    if (indeterminate) $("#dependencyTrack").removeAttribute("aria-valuenow");
    else $("#dependencyTrack").setAttribute("aria-valuenow", String(installPercent));
    $("#dependencyTrack").setAttribute("aria-label", updating ? "更新进度" : "首次初始化总进度");
    putText("#dependencyPercent", indeterminate ? "正在处理…"
      : `${operation === "pluginUpdate" ? "当前阶段" : updating ? "下载进度" : "总进度"} ${installPercent}%`);
    putText("#dependencySpeed", `下载速度 ${speed}`);
    putText("#dependencyEta", `预计剩余 ${eta}`);
    $("#dependencyProgress").hidden = false;
    $("#progressCancel").disabled = !cancellable;
  }

  function applyLauncherUpdate(update) {
    if (!update) return;
    state.launcherUpdate = update;
    putText("#launcherUpdateStatus", update.message);
    const button = $('[data-command="launcher.checkUpdate"]');
    if (button) {
      button.disabled = Boolean(update.busy);
      button.textContent = update.busy ? "正在更新…" : "检查新版本";
    }
  }

  function receive(event) {
    const message = event.data ?? {};
    if (message.type === "snapshot") renderSnapshot(message.state);
    else if (message.type === "status") {
      state.running = Boolean(message.running);
      state.launchState = message.launchState ?? (state.running ? "Running" : "Stopped");
      state.taskBusy = Boolean(message.taskBusy);
      putText("#statusText", message.message);
      $("#statusDot")?.classList.toggle("off", !message.running);
      applyLaunchControls();
      if (attentionAutoNeeded) requestAttentionCheck();
    } else if (message.type === "launcherUpdate") applyLauncherUpdate(message);
    else if (message.type === "attention") {
      if (!attentionMatches(message) || !message.state) return;
      // Identity may be supplied both by the envelope and the state. Do not
      // allow either layer to smuggle a different environment into this page.
      const value = { profileId: message.profileId, pythonPath: message.pythonPath, ...message.state };
      if (!attentionMatches(value)) return;
      applyAttention(value);
    }
    else if (message.type === "components") {
      if (!state.currentProfileId || message.profileId !== state.currentProfileId
        || (message.currentProfileId && message.currentProfileId !== state.currentProfileId)) return;
      mergeComponentPages(message.pages);
      renderComponents();
    }
    else if (message.type === "versions") renderVersions(message.items);
    else if (message.type === "logs") {
      const output = $("#consoleOutput"); if (output) output.textContent = (message.logs ?? []).join("\n");
      scrollConsoleToBottom();
    } else if (message.type === "log") {
      const output = $("#consoleOutput");
      if (output) output.append((output.hasChildNodes() ? "\n" : "") + message.line);
      scrollConsoleToBottom();
    } else if (message.type === "diagnostics") renderDiagnostics(message.items);
    else if (message.type === "progress") applyProgress(message);
    else if (message.type === "progressDone") {
      const operation = message.operation ?? "initialization";
      progressStates.delete(operation);
      if (operation !== progressOperation) return;
      if (progressStates.size) {
        applyProgress([...progressStates.values()].at(-1));
        return;
      }
      $("#dependencyProgress").hidden = true;
      installPercent = 0;
      progressOperation = "initialization";
      $("#dependencyFill").classList.remove("indeterminate");
    }
    else if (message.type === "pluginVersions") {
      state.switchingPlugin = message.plugin;
      const select = $("#pluginVersionChoice"); select.replaceChildren();
      (message.versions ?? []).forEach(version => {
        const option = document.createElement("option"); option.value = version.name;
        option.textContent = `${version.name}  ${version.shortHash ?? ""}  ${prettyDate(version.date)}${version.isCurrent ? "  ✓" : ""}`;
        option.selected = Boolean(version.isCurrent); select.append(option);
      });
      if (select.options.length) $("#pluginVersionDialog").showModal(); else toast("没有可切换的插件版本。");
    } else if (message.type === "toast") toast(message.message);
  }

  document.addEventListener("click", event => {
    const button = event.target.closest("button");
    if (!button) return;
    if (button.disabled) return;
    if (button.dataset.navigate) { navigate(button.dataset.navigate); return; }
    if (button.closest("#componentPackageForm") && button.type === "submit") return;
    if (button.dataset.theme) {
      const theme = button.dataset.theme;
      setTheme(theme); send("settings.setTheme", { theme });
      return;
    }
    if (button.dataset.toggle) {
      const setting = button.dataset.toggle;
      const value = button.getAttribute("aria-pressed") !== "true";
      button.setAttribute("aria-pressed", String(value)); button.classList.toggle("selected", value); button.textContent = value ? "开启" : "关闭";
      send("settings.setValue", { scope: "app", name: setting, value }); return;
    }
    if (button.dataset.settingToggle) {
      const name = button.dataset.settingToggle;
      const value = button.getAttribute("aria-pressed") !== "true";
      button.setAttribute("aria-pressed", String(value)); button.classList.toggle("selected", value);
      send("settings.setValue", { scope: "launch", name, value }); return;
    }
    const nav = button.closest(".rail-btn");
    if (nav) { navigate(nav.dataset.section); return; }
    if (button.dataset.pluginAction === "toggle") {
      const command = button.checked ? "plugins.enable" : "plugins.disable";
      send(command, { plugin: button.dataset.plugin }); return;
    }
    if (button.dataset.command) {
      if (["plugins.cancelSwitch", "plugins.confirmSwitch"].includes(button.dataset.command)) $("#pluginVersionDialog")?.close();
      runCommand(button);
    }
  });

  document.addEventListener("change", event => {
    const field = event.target;
    if (field.matches('[data-plugin-action="toggle"]')) {
      send(field.checked ? "plugins.enable" : "plugins.disable", { plugin: field.dataset.plugin });
    } else if (field.matches("[data-setting]")) {
      const value = field.type === "number" ? Number(field.value) : field.value;
      send("settings.setValue", { scope: "launch", name: field.dataset.setting, value });
    } else if (field.id === "profileSelect") {
      // Hide the old environment immediately, before the host replies.
      state.componentPages = {};
      state.currentProfileId = field.value;
      state.environment = null;
      state.attention = null;
      resetAttentionRequest();
      attentionLastCheck = { key: "", at: 0 };
      attentionAutoNeeded = false;
      state.canRollbackComponents = false;
      $("#componentPackageSearch").value = "";
      $("#componentPackageName").value = "";
      renderComponents();
      renderAttention();
      send("environment.select", { id: field.value });
    }
    else if (field.id === "browserPath") send("settings.setValue", { scope: "app", name: "browserPath", value: field.value });
    else if (field.id === "proxyAddress") send("settings.setValue", { scope: "app", name: "proxyAddress", value: field.value });
    else if (field.id === "pipIndexUrl") send("settings.setValue", { scope: "app", name: "pipIndexUrl", value: field.value });
    else if (field.id === "packageSearch") renderPackages(state.packages);
  });

  $("#pluginInstallForm")?.addEventListener("submit", event => {
    event.preventDefault();
    const repository = $("#pluginUrl").value.trim();
    if (!repository) { toast("请输入插件仓库地址。"); return; }
    send("plugins.install", { repository });
  });
  $("#pluginUrl")?.addEventListener("input", event => {
    $("#installPlugin").disabled = !event.currentTarget.value.trim();
  });
  $("#componentPackageSearch")?.addEventListener("input", () => renderComponent("packages"));
  $("#componentPackageName")?.addEventListener("input", updatePackageInstallControl);
  $("#componentPackageForm")?.addEventListener("submit", event => {
    event.preventDefault();
    if (!$('#componentPackageForm [data-action="install"]').disabled)
      runComponentPackage("install", $("#componentPackageName").value.trim());
  });

  // Dragging and title-bar double-click are handled by WebView2 app-region.
  // Do not also dispatch async drag/maximize messages for the same gesture.
  $("#pluginVersionDialog")?.addEventListener("click", event => {
    if (event.target === event.currentTarget) event.currentTarget.close();
  });

  window.chrome?.webview?.addEventListener("message", receive);
  window.launcherUi = { navigate, setTheme, appendLog: line => receive({ data: { type: "log", line } }) };
  const savedTheme = window.launcherInitialTheme || localStorage.getItem("chuangjie-launcher-theme");
  setTheme(savedTheme);
  const initialPage = location.hash.slice(1);
  navigate(versionPages.has(initialPage) || advancedPages.has(initialPage) || modelPages.has(initialPage) || ["settings", "materials"].includes(initialPage) ? initialPage : "home");
  renderComponents();
  renderAttention();
})();
