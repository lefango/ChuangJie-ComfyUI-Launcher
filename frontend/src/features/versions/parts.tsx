import { useEffect, useRef, useState, type ReactNode } from "react"
import { Check, RefreshCw } from "lucide-react"
import { Button } from "../../components/ui/button"

// The parent keeps all routes mounted. Watch its visibility boundary so a
// portalled dialog cannot stay modal over a different (or outgoing) route.
export function usePageVisibility(route: string) {
  const root = useRef<HTMLDivElement>(null)
  const [active, setActive] = useState(false)
  useEffect(() => {
    const boundary = root.current?.closest<HTMLElement>(`#page-${route}`)
    if (!boundary) { setActive(true); return }
    const update = () => setActive(!boundary.hidden && !boundary.inert && boundary.classList.contains("active"))
    update()
    const observer = new MutationObserver(update)
    observer.observe(boundary, { attributes: true, attributeFilter: ["hidden", "inert", "class"] })
    return () => observer.disconnect()
  }, [route])
  return { root, active }
}
export function EmptyRow({ columns, children }: { columns: number; children: ReactNode }) {
  return <tr><td colSpan={columns} className="component-empty">{children}</td></tr>
}
export function CurrentMarker({ current }: { current: boolean }) {
  return <span className="current-check" role="checkbox" aria-checked={current} aria-label="当前版本">{current && <Check size={14} />}</span>
}
export function RefreshButton({ id, component, label, disabled, onClick }: { id?: string; component?: string; label?: string; disabled?: boolean; onClick: () => void }) {
  return <Button id={id} variant="outline" size="sm" data-command={component ? "components.refresh" : "kernel.refresh"} data-component={component} disabled={disabled} onClick={onClick}><RefreshCw size={14} />{label ?? (component ? "刷新 / 重试" : "刷新列表")}</Button>
}
