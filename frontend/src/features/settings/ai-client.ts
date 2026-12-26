import { useCallback, useEffect, useState, useSyncExternalStore } from "react"
import { sendCommand, subscribe } from "../../bridge/client"
import type { HostMessage } from "../../bridge/contracts"

export type AiModelConfig = {
  id: string
  name: string
  apiBase: string
  model: string
  apiKey: string
  apiKeySet: boolean
  timeout: number
  maxTokens: number
  temperature: number
  systemPrompt: string
  enabled: boolean
}

export type AiConfigs = { configs: AiModelConfig[]; defaultId: string | null }
export type AiChatMessage = { role: "user" | "assistant"; content: string }
export type AiTestResult = { ok: boolean; message: string; elapsedMs: number }
export type AiModelsResult = { models: string[]; elapsedMs: number }
export type AiChatResult = {
  ok: boolean
  content: string
  completionTokens: number
  tokensEstimated: boolean
  elapsedMs: number
  error: string
}

export class HostUnavailableError extends Error {
  constructor(message: string) {
    super(message)
    this.name = "HostUnavailableError"
  }
}

type Pending = {
  responseType: string
  sequence: number
  resolve: (value: unknown) => void
  reject: (error: Error) => void
  timer: ReturnType<typeof setTimeout>
}

const pending = new Map<string, Pending>()
const cacheListeners = new Set<() => void>()
let cache: AiConfigs | null = null
let loadPromise: Promise<AiConfigs> | null = null
let listening = false
let requestSequence = 0
let cacheSequence = 0

function text(value: unknown, fallback = "") {
  return typeof value === "string" ? value : fallback
}

function numberValue(value: unknown, fallback: number, minimum: number, maximum: number, round = false) {
  const parsed = typeof value === "number" ? value : Number(value)
  if (!Number.isFinite(parsed)) return fallback
  const clamped = Math.min(maximum, Math.max(minimum, parsed))
  return round ? Math.round(clamped * 10) / 10 : Math.round(clamped)
}

function normalizeConfig(value: unknown): AiModelConfig | null {
  if (!value || typeof value !== "object" || Array.isArray(value)) return null
  const raw = value as Record<string, unknown>
  const id = text(raw.id).trim()
  if (!id) return null
  return {
    id,
    name: text(raw.name),
    apiBase: text(raw.apiBase),
    model: text(raw.model),
    apiKey: "",
    apiKeySet: raw.apiKeySet === true,
    timeout: numberValue(raw.timeout, 30, 1, 600),
    maxTokens: numberValue(raw.maxTokens, 2048, 1, 1_000_000),
    temperature: numberValue(raw.temperature, 0.7, 0, 2, true),
    systemPrompt: text(raw.systemPrompt),
    enabled: raw.enabled !== false,
  }
}

function normalizeConfigs(message: HostMessage): AiConfigs | null {
  if (!Array.isArray(message.configs)) return null
  const configs = message.configs.map(normalizeConfig).filter((config): config is AiModelConfig => config !== null)
  let defaultId = typeof message.defaultId === "string" ? message.defaultId : null
  if (defaultId && !configs.some(config => config.id === defaultId)) defaultId = null
  return { configs, defaultId }
}

function notifyCache() {
  for (const listener of [...cacheListeners]) listener()
}

function settle(requestId: unknown, responseType: string) {
  if (typeof requestId !== "string") return null
  const entry = pending.get(requestId)
  if (!entry || entry.responseType !== responseType) return null
  pending.delete(requestId)
  clearTimeout(entry.timer)
  return entry
}

function ingest(message: HostMessage) {
  if (message.type === "aiConfigs") {
    const entry = settle(message.requestId, message.type)
    if (!entry) return
    if (message.ok === false) {
      entry.reject(new Error(text(message.error, "AI 配置保存失败。")))
      return
    }
    const payload = normalizeConfigs(message)
    if (!payload) {
      entry.reject(new Error("AI 配置返回的数据格式无效。"))
      return
    }
    if (entry.sequence > cacheSequence || cache === null) {
      cache = payload
      cacheSequence = entry.sequence
      notifyCache()
    }
    entry.resolve(cache)
    return
  }
  if (message.type === "aiTestResult") {
    const entry = settle(message.requestId, message.type)
    if (!entry) return
    entry.resolve({
      ok: message.ok === true,
      message: text(message.message, message.ok === true ? "测试成功" : "测试失败"),
      elapsedMs: numberValue(message.elapsedMs, 0, 0, 3_600_000),
    } satisfies AiTestResult)
    return
  }
  if (message.type === "aiModels") {
    const entry = settle(message.requestId, message.type)
    if (!entry) return
    if (message.ok !== true) {
      entry.reject(new Error(text(message.error, "获取模型列表失败。")))
      return
    }
    if (!Array.isArray(message.models) || message.models.some((model: unknown) => typeof model !== "string")) {
      entry.reject(new Error("模型列表返回的数据格式无效。"))
      return
    }
    entry.resolve({
      models: [...new Set(message.models.map((model: string) => model.trim()).filter(Boolean))],
      elapsedMs: numberValue(message.elapsedMs, 0, 0, 3_600_000),
    } satisfies AiModelsResult)
    return
  }
  if (message.type === "aiChatResult") {
    const entry = settle(message.requestId, message.type)
    if (!entry) return
    entry.resolve({
      ok: message.ok === true,
      content: text(message.content),
      completionTokens: numberValue(message.completionTokens, 0, 0, 10_000_000),
      tokensEstimated: message.tokensEstimated === true,
      elapsedMs: numberValue(message.elapsedMs, 0, 0, 3_600_000),
      error: text(message.error, "请求失败"),
    } satisfies AiChatResult)
  }
}

function ensureListening() {
  if (listening) return
  listening = true
  subscribe(ingest)
}

function request<T>(command: string, responseType: string, payload: Record<string, unknown>, timeoutMs: number) {
  ensureListening()
  const requestId = crypto.randomUUID()
  return new Promise<T>((resolve, reject) => {
    const timer = setTimeout(() => {
      pending.delete(requestId)
      reject(new Error("启动器宿主未响应，请稍后重试。"))
    }, timeoutMs)
    pending.set(requestId, { responseType, sequence: ++requestSequence, resolve: value => resolve(value as T), reject, timer })
    try {
      if (sendCommand(command, { ...payload, requestId })) return
    } catch (error) {
      pending.delete(requestId)
      clearTimeout(timer)
      reject(error instanceof Error ? error : new Error(String(error)))
      return
    }
    pending.delete(requestId)
    clearTimeout(timer)
    reject(new HostUnavailableError("请在创界启动器中运行此功能。"))
  })
}

export function getAiConfigs(timeoutMs = 6000) {
  return request<AiConfigs>("ai.configs.get", "aiConfigs", {}, timeoutMs)
}

function saveConfig(config: AiModelConfig) {
  const payload = {
    id: config.id,
    name: config.name,
    apiBase: config.apiBase,
    model: config.model,
    timeout: config.timeout,
    maxTokens: config.maxTokens,
    temperature: config.temperature,
    systemPrompt: config.systemPrompt,
    enabled: config.enabled,
  }
  const apiKey = config.apiKey.trim()
  return apiKey ? { ...payload, apiKey } : payload
}

export function saveAiConfigs(configs: AiModelConfig[], defaultId: string | null) {
  return request<AiConfigs>("ai.configs.save", "aiConfigs", { configs: configs.map(saveConfig), defaultId }, 20_000)
}

export function testAiConfig(config: AiModelConfig) {
  return request<AiTestResult>("ai.config.test", "aiTestResult", { config: saveConfig(config) }, Math.max(20_000, (config.timeout + 15) * 1000))
}

export function fetchAiModels(config: AiModelConfig) {
  return request<AiModelsResult>("ai.models.list", "aiModels", { config: saveConfig(config) }, Math.max(20_000, (config.timeout + 15) * 1000))
}

export function chatAi(config: AiModelConfig, messages: AiChatMessage[], templatePrompt = "") {
  const prompt = templatePrompt.trim()
  return request<AiChatResult>("ai.chat", "aiChatResult", {
    configId: config.id,
    messages,
    ...(prompt ? { templatePrompt: prompt } : {}),
  }, Math.max(20_000, (config.timeout + 15) * 1000))
}

async function loadAiConfigs(force = false) {
  if (cache && !force) return cache
  if (loadPromise) return loadPromise
  loadPromise = getAiConfigs().finally(() => {
    loadPromise = null
  })
  return loadPromise
}

function subscribeCache(listener: () => void) {
  cacheListeners.add(listener)
  return () => { cacheListeners.delete(listener) }
}

function errorMessage(error: unknown) {
  return error instanceof Error ? error.message : String(error || "未知错误")
}

export function useAiConfigs() {
  const data = useSyncExternalStore(subscribeCache, () => cache, () => null)
  const [loading, setLoading] = useState(data === null)
  const [error, setError] = useState("")
  const refresh = useCallback(async () => {
    setLoading(true)
    setError("")
    let last: unknown = null
    for (let attempt = 0; attempt < 3; attempt++) {
      try {
        await loadAiConfigs(true)
        setLoading(false)
        return
      } catch (reason) {
        last = reason
        if (reason instanceof HostUnavailableError) break
        if (attempt < 2) await new Promise(resolve => setTimeout(resolve, 900))
      }
    }
    setError(errorMessage(last))
    setLoading(false)
  }, [])
  useEffect(() => {
    if (data === null) void refresh()
  }, [data, refresh])
  return {
    configs: data?.configs ?? [],
    defaultId: data?.defaultId ?? null,
    loaded: data !== null,
    loading,
    error,
    refresh,
  }
}
