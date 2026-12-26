import type { MaterialCategory, MaterialItem, MaterialLibrary } from "./storage"

type Operation = "category.save" | "category.delete" | "material.save" | "material.delete"
type Body = { id: string; name?: string; parent?: string; categoryId?: string; note?: string; cover?: string | null }
type Command = { operation: Operation; body: Body; updatedAt: string }
type Result = { library: MaterialLibrary; rootPath: string }
type Snapshot = Result & { pendingCount: number; error: string; retrying: boolean }

export function categoryScope(categories: MaterialCategory[], id: string) {
  const scope = new Set([id])
  let changed = true
  while (changed) {
    changed = false
    for (const category of categories) {
      if (scope.has(category.parent) && !scope.has(category.id)) { scope.add(category.id); changed = true }
    }
  }
  return scope
}

function apply(library: MaterialLibrary, command: Command): MaterialLibrary {
  const { operation, body } = command
  if (operation === "category.save") {
    const category: MaterialCategory = { id: body.id, name: body.name ?? "", parent: body.parent ?? "", cover: body.cover ?? null }
    return { ...library, categories: [...library.categories.filter(item => item.id !== body.id), category] }
  }
  if (operation === "category.delete") {
    const scope = categoryScope(library.categories, body.id)
    return { ...library, categories: library.categories.filter(item => !scope.has(item.id)), materials: library.materials.filter(item => !scope.has(item.categoryId)) }
  }
  if (operation === "material.delete") return { ...library, materials: library.materials.filter(item => item.id !== body.id) }
  const material: MaterialItem = { id: body.id, name: body.name ?? "", categoryId: body.categoryId ?? "", note: body.note ?? "", cover: body.cover ?? null, updatedAt: command.updatedAt }
  return { ...library, materials: [...library.materials.filter(item => item.id !== body.id), material] }
}

export class MaterialSyncQueue {
  private confirmed: Result = { library: { version: 1, revision: 0, categories: [], materials: [] }, rootPath: "" }
  private commands: Command[] = []
  private listeners = new Set<() => void>()
  private flushing = false
  private retrying = false
  private error = ""
  private snapshot: Snapshot = { ...this.confirmed, pendingCount: 0, error: "", retrying: false }
  constructor(private request: (operation: string, body?: unknown, revision?: number) => Promise<Result>) {}
  getSnapshot = () => this.snapshot
  subscribe = (listener: () => void) => { this.listeners.add(listener); return () => { this.listeners.delete(listener) } }
  private emit() {
    this.snapshot = { ...this.confirmed, library: this.commands.reduce(apply, this.confirmed.library), pendingCount: this.commands.length, error: this.error, retrying: this.retrying }
    this.listeners.forEach(listener => listener())
  }
  initialize(result: Result) { this.confirmed = result; this.emit() }
  enqueue(operation: Operation, body: Body) {
    const command = { operation, body: { ...body }, updatedAt: new Date().toISOString() }
    this.commands.push(command)
    this.emit()
    void this.flush()
  }
  private async flush() {
    if (this.flushing || this.retrying || this.error) return
    this.flushing = true
    try {
      while (this.commands.length) {
        const command = this.commands[0]
        try {
          this.confirmed = await this.request(command.operation, command.body, this.confirmed.library.revision)
          this.commands.shift()
          this.emit()
        } catch (error) {
          this.error = error instanceof Error ? error.message : "素材库后台同步失败。"
          this.emit()
          break
        }
      }
    } finally { this.flushing = false }
  }
  async retry() {
    if (this.flushing || this.retrying || !this.error) return
    this.retrying = true
    this.emit()
    try {
      this.confirmed = await this.request("library")
      while (this.commands.length) {
        const first = this.commands[0]
        const records = first.operation === "category.delete" ? this.confirmed.library.categories : first.operation === "material.delete" ? this.confirmed.library.materials : null
        if (!records || records.some(item => item.id === first.body.id)) break
        this.commands.shift()
      }
      this.error = ""
    } catch (error) {
      this.error = error instanceof Error ? error.message : "素材库读取失败，待同步修改仍保留在本页。"
    } finally {
      this.retrying = false
      this.emit()
    }
    void this.flush()
  }
  async discard() {
    if (this.flushing || this.retrying || !this.error) return false
    const withdrawn = new Set(this.commands)
    this.retrying = true
    this.emit()
    try {
      this.confirmed = await this.request("library")
      this.commands = this.commands.filter(command => !withdrawn.has(command))
      this.error = ""
    } catch (error) {
      this.error = error instanceof Error ? error.message : "无法核对素材库，待同步修改仍保留在本页。"
      return false
    } finally {
      this.retrying = false
      this.emit()
    }
    void this.flush()
    return true
  }
}
