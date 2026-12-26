import type { MaterialCategory } from "./storage"

export function categoryChain(categories: MaterialCategory[], id: string) {
  const byId = new Map(categories.map(item => [item.id, item]))
  const chain: MaterialCategory[] = []
  const seen = new Set<string>()
  let current = id
  while (current) {
    const item = byId.get(current)
    if (!item || seen.has(item.id)) break
    seen.add(item.id)
    chain.unshift(item)
    current = item.parent
  }
  return chain
}

export function categoryPath(categories: MaterialCategory[], id: string) {
  return categoryChain(categories, id).map(item => item.name).join(" / ")
}
