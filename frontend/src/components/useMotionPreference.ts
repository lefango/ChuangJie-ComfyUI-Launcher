import { useSyncExternalStore } from "react"

// Motion 15's hook snapshots this value at mount. Subscribe explicitly so an
// operating-system preference change also affects already-mounted pages.
const media = window.matchMedia("(prefers-reduced-motion: reduce)")
const subscribe = (listener: () => void) => {
  media.addEventListener("change", listener)
  return () => media.removeEventListener("change", listener)
}
export function useReducedMotion() { return useSyncExternalStore(subscribe, () => media.matches) }
