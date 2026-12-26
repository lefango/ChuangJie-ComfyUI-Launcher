import { sendCommand, subscribe } from "../../bridge/client"
import type { MaterialCategory, MaterialItem, MaterialLibrary } from "./storage"
import { categoryScope } from "./sync"

export type ShareSelection = { all: boolean; categories: Record<string, boolean>; materials: Record<string, boolean> }
export type ShareDefaults = { selection: ShareSelection; duration: number; unit: "minutes" | "hours"; note: string; hasPassword: boolean }
export type Share = { token: string; selection: ShareSelection; expiresAt: string; note: string; cancelled: boolean; hasPassword: boolean; url: string | null }
export type ShareState = { defaults: ShareDefaults; shares: Share[]; networkError?: string }

export function emptySelection(all = false): ShareSelection {
  return { all, categories: {}, materials: {} }
}

export function categorySelected(selection: ShareSelection, categories: Map<string, MaterialCategory>, id: string): boolean {
  let current = id
  while (current) {
    if (Object.hasOwn(selection.categories,current)) return selection.categories[current]
    current = categories.get(current)?.parent ?? ""
  }
  return selection.all
}

export function materialSelected(selection: ShareSelection, categories: Map<string, MaterialCategory>, item: MaterialItem): boolean {
  return Object.hasOwn(selection.materials,item.id) ? selection.materials[item.id] : categorySelected(selection,categories,item.categoryId)
}

export function toggleMaterial(selection: ShareSelection, categories: Map<string, MaterialCategory>, item: MaterialItem): ShareSelection {
  const materials = { ...selection.materials }
  const desired = !materialSelected(selection,categories,item)
  if (desired === categorySelected(selection,categories,item.categoryId)) delete materials[item.id]
  else Object.defineProperty(materials,item.id,{ value:desired,enumerable:true,configurable:true,writable:true })
  return { ...selection,materials }
}

export function toggleFolder(selection: ShareSelection, library: MaterialLibrary, category: MaterialCategory): ShareSelection {
  const scope = categoryScope(library.categories,category.id)
  const byId = new Map(library.categories.map(item => [item.id,item]))
  const desired = !categorySelected(selection,byId,category.id)
  const categories = Object.fromEntries(Object.entries(selection.categories).filter(([id]) => !scope.has(id)))
  if (desired !== categorySelected(selection,byId,category.parent))
    Object.defineProperty(categories,category.id,{ value:desired,enumerable:true,configurable:true,writable:true })
  const inside = new Set(library.materials.filter(item => scope.has(item.categoryId)).map(item => item.id))
  const materials = Object.fromEntries(Object.entries(selection.materials).filter(([id]) => !inside.has(id)))
  return { ...selection,categories,materials }
}

export function requestShares(action: string, body: Record<string, unknown> = {}) {
  return new Promise<ShareState>((resolve,reject) => {
    const requestId = crypto.randomUUID()
    const stop = subscribe(message => {
      if (message.type !== "shares.result" || message.requestId !== requestId) return
      clearTimeout(timer)
      stop()
      if (message.ok) resolve(message as unknown as ShareState)
      else reject(new Error(message.error || "分享操作失败。"))
    })
    const timer = setTimeout(() => {
      stop()
      reject(new Error("分享服务响应超时，请在分享管理中核对。"))
    }, 150_000)
    try {
      if (sendCommand("shares.request",{ requestId,action,body })) return
      throw new Error("请在创界启动器中管理分享。")
    } catch (error) {
      clearTimeout(timer)
      stop()
      reject(error)
    }
  })
}
