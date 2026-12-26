import { sendCommand, subscribe } from "../../bridge/client"

export type MaterialCategory = { id: string; name: string; parent: string; cover?: string | null }
export type MaterialItem = { id: string; name: string; categoryId: string; note: string; cover: string | null; updatedAt: string }
export type MaterialLibrary = { version: 1; revision: number; legacyImported?: boolean; categories: MaterialCategory[]; materials: MaterialItem[] }
type MaterialResult = { library: MaterialLibrary; rootPath: string }

export function requestMaterials(operation: string, body: unknown = {}, revision?: number) {
  return new Promise<MaterialResult>((resolve, reject) => {
    const requestId = crypto.randomUUID()
    const timer = globalThis.setTimeout(() => {
      stop()
      reject(new Error("素材库尚未返回结果，后台可能已经完成；待同步修改暂留本页，请核对后重试。"))
    }, 120_000)
    const stop = subscribe(message => {
      if (message.type !== "materials.result" || message.requestId !== requestId) return
      globalThis.clearTimeout(timer)
      stop()
      if (!message.ok) { reject(new Error(message.error || "素材保存失败，请检查素材库文件夹权限后重试。")); return }
      const library = message.library as MaterialLibrary
      if (library?.version !== 1 || !Array.isArray(library.categories) || !Array.isArray(library.materials) || !Number.isSafeInteger(library.revision)) {
        reject(new Error("素材库返回的数据格式无效，请重新打开素材页。"))
        return
      }
      resolve({ library, rootPath: String(message.rootPath ?? "") })
    })
    try {
      if (sendCommand("materials.request", { requestId, operation, body, revision })) return
      globalThis.clearTimeout(timer)
      stop()
      reject(new Error("请在创界启动器中管理素材，素材将保存在安装根目录的“素材库”文件夹。"))
    } catch (error) {
      globalThis.clearTimeout(timer)
      stop()
      reject(error)
    }
  })
}
