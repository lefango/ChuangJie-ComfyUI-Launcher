import { themeNames } from "./bridge/contracts"
import { normalizeTheme, type Theme } from "./bridge/contracts"

export { normalizeTheme, type Theme }
export const themes = Object.entries(themeNames).map(([id, name]) => ({ id: id as Theme, name }))
export const samplePrefix = "chuangjie-react-sample:v1:"
export const scenario = new URLSearchParams(location.search).get("scenario") ?? "normal"

// Sample storage is completely separate from the installed launcher's settings.
export function readSample<T>(key: string, fallback: T): T {
  try {
    const raw = localStorage.getItem(samplePrefix + key)
    return raw === null ? fallback : (JSON.parse(raw) as T)
  } catch {
    return fallback
  }
}
export function writeSample(key: string, value: unknown): boolean {
  try {
    if (value === null) localStorage.removeItem(samplePrefix + key)
    else localStorage.setItem(samplePrefix + key, JSON.stringify(value))
    return true
  } catch {
    return false
  }
}
export type Settings = {
  theme: Theme
  autoOpen: boolean
  browser: string
  proxy: string
  pip: string
}
export const defaultSettings: Settings = {
  theme: "gold",
  autoOpen: true,
  browser: "",
  proxy: "",
  pip: "https://pypi.org/simple",
}
export function initialSettings(): Settings {
  const saved = readSample<Partial<Settings>>("settings", {})
  const requested = new URLSearchParams(location.search).get("theme")
  return { ...defaultSettings, ...saved, theme: normalizeTheme(requested ?? saved.theme) }
}
export type LoraRecord = {
  id: string
  name: string
  file: string
  trigger: string
  notes: string
  categories: string[]
  cover: string | null
  revision: number
}
export const initialRecords: LoraRecord[] = [
  {
    id: "landscape",
    name: "山海 · 氛围光影",
    file: "landscape/landscape_light_v2.safetensors",
    trigger: "landscape light, soft atmosphere",
    notes: "自然光影与远山层次，建议权重 0.6–0.8。",
    categories: ["style"],
    cover: null,
    revision: 3,
  },
  {
    id: "film",
    name: "电影质感",
    file: "style/film_texture.safetensors",
    trigger: "cinematic, film texture",
    notes: "柔和颗粒与自然色彩。",
    categories: ["style"],
    cover: null,
    revision: 1,
  },
  {
    id: "portrait",
    name: "人像 · 柔光",
    file: "portrait/soft_light.safetensors",
    trigger: "soft light portrait",
    notes: "柔光人像。",
    categories: ["portrait"],
    cover: null,
    revision: 2,
  },
  {
    id: "detail",
    name: "细节增强",
    file: "detail_enhancer.safetensors",
    trigger: "fine details",
    notes: "",
    categories: [],
    cover: null,
    revision: 1,
  },
]
export type SampleCategory = { id: string; name: string; cover?: string | null }
export const initialCategories: SampleCategory[] = [
  { id: "style", name: "风格" },
  { id: "portrait", name: "人像" },
]
export const sampleDelay = () => new Promise<void>((resolve) => setTimeout(resolve, 620))

export async function prepareCover(file: File): Promise<string> {
  if (!file.type.startsWith("image/") || file.size > 20 * 1024 * 1024) {
    throw new Error("请选择不超过 20MiB 的图片；保存时将缩为 512px PNG。")
  }
  const bitmap = await createImageBitmap(file)
  try {
    const scale = Math.min(1, 512 / Math.max(bitmap.width, bitmap.height))
    const canvas = document.createElement("canvas")
    canvas.width = Math.max(1, Math.round(bitmap.width * scale))
    canvas.height = Math.max(1, Math.round(bitmap.height * scale))
    canvas.getContext("2d")!.drawImage(bitmap, 0, 0, canvas.width, canvas.height)
    const cover = canvas.toDataURL("image/png")
    if (cover.split(",")[1].length > 2796200) throw new Error("封面超过 2MiB，请换用较小的图片。")
    return cover
  } finally {
    bitmap.close()
  }
}
