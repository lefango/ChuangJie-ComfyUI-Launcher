import { useState, type ReactNode } from "react"
import { motion } from "motion/react"
import { useReducedMotion } from "./useMotionPreference"
import { easeOut } from "./motion"

// One instance per route preserves edits and scroll. Only two surfaces paint.
// Reversal reuses the current transform rather than remounting the old page.
export function RouteSurfaces({ route, routes, children }: { route: string; routes: readonly string[]; children: (route: string) => ReactNode }) {
  const reduced = useReducedMotion()
  const [presence, setPresence] = useState({ current: route, previous: "" })
  if (presence.current !== route) setPresence({ current: route, previous: presence.current })
  return <div className="route-surfaces">{routes.map(id => {
    const active = id === route
    const outgoing = id === presence.previous && !active
    return <motion.section key={id} id={`page-${id}`} className={`page route-surface ${active ? "active" : ""} ${outgoing ? "outgoing" : ""}`}
      hidden={!active && !outgoing} inert={!active} aria-hidden={!active} data-page={active ? id : undefined}
      initial={false} animate={{ opacity: active ? 1 : 0, x: reduced || active ? 0 : outgoing ? -7 : 15 }}
      transition={{ duration: reduced ? 0 : active ? 0.29 : 0.13, ease: easeOut }}
      onAnimationComplete={() => { if (outgoing) setPresence(value => value.previous === id ? { ...value, previous: "" } : value) }}>
      {children(id)}
    </motion.section>
  })}</div>
}
