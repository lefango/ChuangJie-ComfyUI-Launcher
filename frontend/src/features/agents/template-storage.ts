export type PromptTemplate = {
  id: string
  name: string
  category: string
  content: string
}

export const promptTemplateMaxLength = 20_000
export const promptTemplateNameMaxLength = 100
export const promptTemplateCategoryMaxLength = 40
export const promptTemplateLimit = 100

const storageKey = "chuangjie.agents.prompt-templates.v1"

function normalizeTemplate(value: unknown): PromptTemplate | null {
  if (!value || typeof value !== "object" || Array.isArray(value)) return null
  const raw = value as Record<string, unknown>
  const id = typeof raw.id === "string" ? raw.id.trim() : ""
  const name = typeof raw.name === "string" ? raw.name.trim().slice(0, promptTemplateNameMaxLength) : ""
  const category = typeof raw.category === "string"
    ? raw.category.trim().slice(0, promptTemplateCategoryMaxLength) || "未分类"
    : "未分类"
  const content = typeof raw.content === "string"
    ? raw.content.trim().slice(0, promptTemplateMaxLength)
    : ""
  if (!id || !name || !content) return null
  return { id, name, category, content }
}

export function loadPromptTemplates(): PromptTemplate[] {
  try {
    const raw = localStorage.getItem(storageKey)
    if (!raw) return []
    const parsed: unknown = JSON.parse(raw)
    if (!Array.isArray(parsed)) return []

    const result: PromptTemplate[] = []
    const ids = new Set<string>()
    for (const item of parsed) {
      const template = normalizeTemplate(item)
      if (!template || ids.has(template.id)) continue
      ids.add(template.id)
      result.push(template)
      if (result.length === promptTemplateLimit) break
    }
    return result
  } catch {
    return []
  }
}

export function savePromptTemplates(templates: PromptTemplate[]) {
  if (templates.length > promptTemplateLimit) throw new Error(`最多保存 ${promptTemplateLimit} 个提示词模板。`)
  const normalized = templates.map(normalizeTemplate)
  if (normalized.some(template => template === null)) throw new Error("模板名称和内容不能为空。")
  const ids = new Set<string>()
  for (const template of normalized) {
    if (!template) continue
    if (ids.has(template.id)) throw new Error("模板标识重复，请重试。")
    ids.add(template.id)
  }
  localStorage.setItem(storageKey, JSON.stringify(normalized))
}
