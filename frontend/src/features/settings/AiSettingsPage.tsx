import { useCallback, useEffect, useRef, useState } from "react"
import { Eye, EyeOff, Plus, Trash2 } from "lucide-react"
import { Button } from "../../components/ui/button"
import { Input } from "../../components/ui/input"
import { Switch } from "../../components/ui/switch"
import {
  fetchAiModels,
  saveAiConfigs,
  testAiConfig,
  useAiConfigs,
  type AiConfigs,
  type AiModelConfig,
} from "./ai-client"

type SaveState = "idle" | "saving" | "saved" | "error"

function newConfig(): AiModelConfig {
  return {
    id: crypto.randomUUID(),
    name: "新配置",
    apiBase: "",
    model: "",
    apiKey: "",
    apiKeySet: false,
    timeout: 30,
    maxTokens: 2048,
    temperature: 0.7,
    systemPrompt: "",
    enabled: true,
  }
}

function clampNumber(field: "timeout" | "maxTokens" | "temperature", value: number) {
  const safe = Number.isFinite(value) ? value : 0
  if (field === "timeout") return Math.min(600, Math.max(1, Math.round(safe)))
  if (field === "maxTokens") return Math.min(1_000_000, Math.max(1, Math.round(safe)))
  return Math.min(2, Math.max(0, Math.round(safe * 10) / 10))
}

function errorText(error: unknown) {
  return error instanceof Error ? error.message : String(error || "未知错误")
}

function NumberField({ id, label, required = false, field, value, step, onCommit }: {
  id?: string; label: string; required?: boolean; field: "timeout" | "maxTokens" | "temperature"; value: number; step: number; onCommit: (value: number) => void
}) {
  const change = (next: number) => onCommit(clampNumber(field, next))
  return <div className="ai-form-row">
    <span className="ai-label">{required && <span className="ai-required">*</span>}{label}</span>
    <div className="ai-stepper">
      <button type="button" aria-label={`减小${label}`} onClick={() => change(value - step)}>−</button>
      <input id={id} className="ai-stepper-value" type="number" value={value} aria-label={label} onChange={event => change(Number(event.target.value))} />
      <button type="button" aria-label={`增加${label}`} onClick={() => change(value + step)}>+</button>
    </div>
  </div>
}

export function AiSettingsPage() {
  const live = useAiConfigs()
  const [payload, setPayload] = useState<AiConfigs>({ configs: [], defaultId: null })
  const payloadRef = useRef(payload)
  const initialized = useRef(false)
  const [selectedId, setSelectedId] = useState<string | null>(null)
  const [revealKey, setRevealKey] = useState(false)
  const [testing, setTesting] = useState(false)
  const [fetchingModels, setFetchingModels] = useState(false)
  const modelRequest = useRef(0)
  const [fetchedModels, setFetchedModels] = useState<string[]>([])
  const [modelStatus, setModelStatus] = useState<{ ok: boolean; text: string } | null>(null)
  const [testStatus, setTestStatus] = useState<{ ok: boolean; text: string } | null>(null)
  const [saveState, setSaveState] = useState<SaveState>("idle")
  const [saveError, setSaveError] = useState("")
  const dirtyRef = useRef(0)
  const [dirty, setDirty] = useState(0)
  const savedDirtyRef = useRef(0)
  const savingRef = useRef(false)
  const saveTimer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined)
  const saveNowRef = useRef<((force?: boolean) => Promise<void>) | null>(null)
  const { configs, defaultId } = payload
  const selected = configs.find(config => config.id === selectedId) ?? null

  useEffect(() => {
    if (initialized.current || !live.loaded) return
    initialized.current = true
    const next = { configs: live.configs.map(config => ({ ...config, apiKey: "" })), defaultId: live.defaultId }
    payloadRef.current = next
    setPayload(next)
    setSelectedId(next.configs[0]?.id ?? null)
    setSaveState("saved")
  }, [live.loaded, live.configs, live.defaultId])

  function change(mutator: (current: AiConfigs) => AiConfigs) {
    const next = mutator(payloadRef.current)
    payloadRef.current = next
    setPayload(next)
    dirtyRef.current += 1
    setDirty(dirtyRef.current)
    setTestStatus(null)
  }

  function update(id: string, patch: Partial<AiModelConfig>) {
    change(current => ({ ...current, configs: current.configs.map(config => config.id === id ? { ...config, ...patch } : config) }))
    if (Object.prototype.hasOwnProperty.call(patch, "apiBase") || Object.prototype.hasOwnProperty.call(patch, "apiKey")) {
      modelRequest.current += 1
      setFetchingModels(false)
      setFetchedModels([])
      setModelStatus(null)
    }
  }

  function addConfig() {
    const next = newConfig()
    change(current => ({ ...current, configs: [...current.configs, next], defaultId: current.defaultId ?? next.id }))
    modelRequest.current += 1
    setSelectedId(next.id)
    setFetchingModels(false)
    setFetchedModels([])
    setModelStatus(null)
    setRevealKey(false)
    setTestStatus(null)
  }

  function removeConfig(id: string) {
    const current = payloadRef.current
    const rest = current.configs.filter(config => config.id !== id)
    const nextDefault = current.defaultId === id ? rest.find(config => config.enabled)?.id ?? null : current.defaultId
    change(() => ({ configs: rest, defaultId: nextDefault }))
    if (selectedId === id) {
      modelRequest.current += 1
      setSelectedId(rest[0]?.id ?? null)
      setFetchingModels(false)
      setFetchedModels([])
      setModelStatus(null)
    }
    setTestStatus(null)
  }

  function toggleDefault(id: string, value: boolean) {
    change(current => ({
      defaultId: value ? id : current.defaultId === id ? null : current.defaultId,
      configs: value ? current.configs.map(config => config.id === id ? { ...config, enabled: true } : config) : current.configs,
    }))
  }

  const saveNow = useCallback(async (force = false) => {
    if (!initialized.current || savingRef.current) return
    const targetDirty = dirtyRef.current
    if (!force && targetDirty === savedDirtyRef.current) return
    savingRef.current = true
    setSaveState("saving")
    setSaveError("")
    try {
      const current = payloadRef.current
      const result = await saveAiConfigs(current.configs, current.defaultId)
      savedDirtyRef.current = targetDirty
      if (dirtyRef.current === targetDirty) {
        const merged = { configs: result.configs.map(config => ({ ...config, apiKey: "" })), defaultId: result.defaultId }
        payloadRef.current = merged
        setPayload(merged)
        if (!merged.configs.some(config => config.id === selectedId)) setSelectedId(merged.configs[0]?.id ?? null)
      }
      setSaveState("saved")
    } catch (error) {
      setSaveState("error")
      setSaveError(errorText(error))
    } finally {
      savingRef.current = false
      if (dirtyRef.current !== targetDirty) {
        clearTimeout(saveTimer.current)
        saveTimer.current = setTimeout(() => { void saveNowRef.current?.() }, 0)
      }
    }
  }, [selectedId])
  saveNowRef.current = saveNow

  useEffect(() => {
    if (!initialized.current || dirty === 0 || dirty === savedDirtyRef.current) return
    setSaveState("saving")
    clearTimeout(saveTimer.current)
    saveTimer.current = setTimeout(() => { void saveNowRef.current?.() }, 500)
    return () => clearTimeout(saveTimer.current)
  }, [dirty])

  async function testConfig() {
    if (!selected) return
    setTesting(true)
    setTestStatus(null)
    try {
      const result = await testAiConfig(selected)
      setTestStatus({
        ok: result.ok,
        text: result.ok ? `测试成功（耗时 ${(result.elapsedMs / 1000).toFixed(2)} 秒）` : `测试失败：${result.message}`,
      })
    } catch (error) {
      setTestStatus({ ok: false, text: `测试失败：${errorText(error)}` })
    } finally {
      setTesting(false)
    }
  }

  async function getModels() {
    if (!selected) return
    const requestId = ++modelRequest.current
    setFetchingModels(true)
    setFetchedModels([])
    setModelStatus(null)
    try {
      const result = await fetchAiModels(selected)
      if (requestId !== modelRequest.current) return
      setFetchedModels(result.models)
      setModelStatus({
        ok: result.models.length > 0,
        text: result.models.length > 0 ? "获取到 " + result.models.length + " 个模型" : "服务没有返回可用模型，请检查配置后重试。",
      })
    } catch (error) {
      if (requestId === modelRequest.current) setModelStatus({ ok: false, text: "获取模型失败：" + errorText(error) })
    } finally {
      if (requestId === modelRequest.current) setFetchingModels(false)
    }
  }

  if (!live.loaded) {
    return <div className="standard-page"><div className="ai-page">
      <section className="ai-editor-card">
        <div className="ai-editor-empty">
          {live.error ? <>
            <p>无法读取在线 AI 配置：{live.error}</p>
            <Button variant="outline" onClick={() => void live.refresh()}>重试读取</Button>
          </> : <p>正在读取在线 AI 配置…</p>}
        </div>
      </section>
    </div></div>
  }

  return <div className="standard-page"><div className="ai-page">
    <aside className="ai-list-card">
      <div className="ai-list-head"><h2>AI模型列表</h2><Button id="aiAddConfig" variant="outline" size="sm" onClick={addConfig}><Plus size={14} />添加配置</Button></div>
      <div className="ai-list" role="list">
        {configs.length === 0 ? <p className="empty-message">还没有 AI 配置，点击“添加配置”开始。</p> : configs.map(config => (
          <div key={config.id} role="listitem" tabIndex={0} className={`ai-config-card${selected?.id === config.id ? " selected" : ""}`}
            onClick={() => { modelRequest.current += 1; setSelectedId(config.id); setRevealKey(false); setTestStatus(null); setFetchingModels(false); setFetchedModels([]); setModelStatus(null) }}
            onKeyDown={event => { if (event.key === "Enter" || event.key === " ") { event.preventDefault(); setSelectedId(config.id) } }}>
            <span className="ai-config-title"><strong>{config.name.trim() || "未命名配置"}</strong>
              <span className="ai-config-badges">{defaultId === config.id && <span className="ai-default-badge">默认</span>}
                <Button variant="ghost" size="icon-xs" aria-label={`删除配置 ${config.name || "未命名"}`} onClick={event => { event.stopPropagation(); removeConfig(config.id) }}><Trash2 size={14} /></Button>
              </span></span>
            <span className="ai-config-model">{config.model.trim() || "未设置模型"}</span>
          </div>
        ))}
      </div>
    </aside>
    <section className="ai-editor-card" aria-label="编辑AI配置">
      {selected ? <>
        <header className="ai-editor-head">
          <div className="ai-editor-title"><h2>编辑AI配置</h2><span className="ai-chip">兼容 OpenAI 格式，自动补全接口路径</span></div>
          <div className="ai-head-actions">
            <span id="aiSaveStatus" className={`ai-save-status ${saveState === "error" ? "error-text" : saveState === "saved" ? "success-text" : ""}`} role="status">
              {saveState === "saving" ? "正在保存…" : saveState === "error" ? `保存失败：${saveError}` : saveState === "saved" ? "已自动保存" : ""}
            </span>
            {saveState === "error" && <Button variant="outline" size="sm" onClick={() => void saveNow(true)}>重试保存</Button>}
            {testStatus && <span id="aiTestStatus" className={`ai-test-status ${testStatus.ok ? "success-text" : "error-text"}`} role="status">{testStatus.text}</span>}
            <label className="ai-head-toggle">启用此配置<Switch checked={selected.enabled} aria-label="启用此配置" onCheckedChange={value => update(selected.id, { enabled: value })} /></label>
            <label className="ai-head-toggle">设为默认配置<Switch checked={defaultId === selected.id} aria-label="设为默认配置" onCheckedChange={value => toggleDefault(selected.id, value)} /></label>
            <Button id="aiConfigTest" variant="outline" disabled={testing} onClick={() => void testConfig()}>{testing ? "测试中…" : "测试"}</Button>
          </div>
        </header>
        <div className="ai-form">
          <div className="ai-form-row"><span className="ai-label"><span className="ai-required">*</span>配置名称</span><Input id="aiConfigName" value={selected.name} placeholder="例如 dpk" maxLength={100} aria-label="配置名称" onChange={event => update(selected.id, { name: event.target.value })} /></div>
          <div className="ai-form-row"><span className="ai-label"><span className="ai-required">*</span>API地址</span><Input id="aiConfigApiBase" value={selected.apiBase} placeholder="https://api.deepseek.com/v1" maxLength={500} aria-label="API地址" onChange={event => update(selected.id, { apiBase: event.target.value })} /></div>
          <div className="ai-form-row align-top"><label className="ai-label" htmlFor="aiConfigModel"><span className="ai-required">*</span>模型名称</label><div className="ai-model-field"><div className="ai-model-picker"><select id="aiConfigModel" value={selected.model} disabled={fetchingModels || fetchedModels.length === 0} aria-label="模型名称" onChange={event => update(selected.id, { model: event.target.value })}><option value="">请先获取模型列表</option>{selected.model && !fetchedModels.includes(selected.model) && <option value={selected.model}>{selected.model}（当前保存）</option>}{fetchedModels.map(model => <option key={model} value={model}>{model}</option>)}</select><Button id="aiFetchModels" variant="outline" disabled={fetchingModels || !selected.apiBase.trim()} onClick={() => void getModels()}>{fetchingModels ? "获取中…" : "获取模型"}</Button></div>{modelStatus && <span id="aiModelsStatus" className={modelStatus.ok ? "success-text" : "error-text"} role="status" aria-live="polite">{modelStatus.text}</span>}</div></div>
          <div className="ai-form-row"><span className="ai-label">API密钥</span><span className="ai-secret"><Input id="aiConfigKey" type={revealKey ? "text" : "password"} value={selected.apiKey} placeholder={selected.apiKeySet ? "已保存（留空保持不变）" : "sk-..."} autoComplete="off" maxLength={4096} aria-label="API密钥" onChange={event => update(selected.id, { apiKey: event.target.value })} /><Button variant="ghost" size="icon" aria-label={revealKey ? "隐藏API密钥" : "显示API密钥"} onClick={() => setRevealKey(value => !value)}>{revealKey ? <EyeOff size={14} /> : <Eye size={14} />}</Button></span></div>
          <NumberField id="aiConfigTimeout" label="超时时间" required field="timeout" value={selected.timeout} step={1} onCommit={value => update(selected.id, { timeout: value })} />
          <NumberField label="最大令牌数" field="maxTokens" value={selected.maxTokens} step={128} onCommit={value => update(selected.id, { maxTokens: value })} />
          <NumberField label="温度参数" field="temperature" value={selected.temperature} step={0.1} onCommit={value => update(selected.id, { temperature: value })} />
          <div className="ai-form-row align-top"><label className="ai-label" htmlFor="aiConfigSystemPrompt">提示词注入</label><textarea id="aiConfigSystemPrompt" className="form-textarea" rows={4} value={selected.systemPrompt} maxLength={2000} placeholder="每次对话自动发送给此模型的系统提示词（可选）" onChange={event => update(selected.id, { systemPrompt: event.target.value })} /></div>
        </div>
      </> : <div className="ai-editor-empty"><p>选择左侧配置，或添加新的 AI 配置。</p></div>}
    </section>
  </div></div>
}
