import { useEffect, useRef, useState, type ReactNode, type RefObject } from "react"
import { AnimatePresence, motion } from "motion/react"
import { useReducedMotion } from "./useMotionPreference"
import { Dialog as DialogPrimitive } from "radix-ui"
import { X } from "lucide-react"

export const selectionSpring = { type: "spring", stiffness: 460, damping: 40, mass: 1 } as const
export const railSpring = { type: "spring", stiffness: 380, damping: 38, mass: 1 } as const
export const easeOut = [0.22, 1, 0.36, 1] as const

// Preserve the current surface while it exits, including an unfinished entrance.
// Rapid navigation retains at most the latest outgoing and incoming surfaces.
export function PageTransition({
  route,
  children,
}: {
  route: string
  children: (route: string) => ReactNode
}) {
  const reduced = useReducedMotion()
  const [surfaces, setSurfaces] = useState({
    current: { route, key: 0 },
    previous: null as { route: string; key: number } | null,
  })
  if (route !== surfaces.current.route) {
    setSurfaces({
      current: { route, key: surfaces.current.key + 1 },
      previous: surfaces.current,
    })
  }
  const visible = surfaces.previous ? [surfaces.previous, surfaces.current] : [surfaces.current]
  return (
    <div className="page-stack">
      {visible.map((surface) => {
        const outgoing = surface.key !== surfaces.current.key
        return (
          <motion.div
            key={surface.key}
            className={`page-layer ${outgoing ? "outgoing" : "current"}`}
            data-page={outgoing ? undefined : surface.route}
            inert={outgoing}
            aria-hidden={outgoing || undefined}
            initial={{ opacity: 0, y: reduced ? 0 : 5 }}
            animate={{ opacity: outgoing ? 0 : 1, y: reduced ? 0 : outgoing ? -3 : 0 }}
            transition={{ duration: reduced ? 0 : outgoing ? 0.1 : 0.22, ease: easeOut }}
            onAnimationComplete={() => {
              if (outgoing)
                setSurfaces((current) =>
                  current.previous?.key === surface.key ? { ...current, previous: null } : current,
                )
            }}
          >
            {children(surface.route)}
          </motion.div>
        )
      })}
    </div>
  )
}

// Radix owns modality, dismissal and focus. Motion owns only visual presence.
// forceMount keeps the focus scope alive through exit and allows reversal.
export function PresenceDialog({
  open,
  onOpenChange,
  title,
  description,
  children,
  className = "",
  busy = false,
  returnFocus,
  headerActions,
}: {
  open: boolean
  onOpenChange: (open: boolean) => void
  title: string
  description?: string
  children: ReactNode
  className?: string
  busy?: boolean
  returnFocus?: RefObject<HTMLElement | null>
  headerActions?: ReactNode
}) {
  const reduced = useReducedMotion()
  const fallbackFocus = useRef<HTMLElement | null>(null)
  const panel = useRef<HTMLElement | null>(null)
  useEffect(() => {
    if (panel.current) panel.current.inert = !open
  }, [open])
  function changeOpen(next: boolean) {
    if (!busy) onOpenChange(next)
  }
  const closeButton = <DialogPrimitive.Close className="icon-button" aria-label="关闭" disabled={busy}>
    <X size={18} />
  </DialogPrimitive.Close>
  return (
    <DialogPrimitive.Root open={open} onOpenChange={changeOpen}>
      <AnimatePresence
        onExitComplete={() => {
          if (open) return
          const target = returnFocus?.current ?? fallbackFocus.current
          if (target?.isConnected) target.focus({ preventScroll: true })
        }}
      >
        {open && (
          <DialogPrimitive.Portal key="dialog" forceMount>
            <DialogPrimitive.Overlay forceMount asChild>
              <motion.div
                className="dialog-overlay"
                initial={{ opacity: 0 }}
                animate={{ opacity: 1 }}
                exit={{ opacity: 0, transition: { duration: reduced ? 0 : 0.12 } }}
                transition={{ duration: reduced ? 0 : 0.14 }}
              />
            </DialogPrimitive.Overlay>
            <DialogPrimitive.Content
              forceMount
              asChild
              onOpenAutoFocus={() => {
                fallbackFocus.current =
                  document.activeElement instanceof HTMLElement ? document.activeElement : null
              }}
              onCloseAutoFocus={(event) => {
                event.preventDefault()
              }}
              onEscapeKeyDown={(event) => {
                if (busy) event.preventDefault()
              }}
              onPointerDownOutside={(event) => {
                if (busy) event.preventDefault()
              }}
            >
              <motion.section
                ref={panel}
                className={`dialog-panel ${className}`}
                initial={{ opacity: 0, y: reduced ? 0 : 6, scale: reduced ? 1 : 0.985 }}
                animate={{ opacity: 1, y: 0, scale: 1 }}
                exit={{
                  opacity: 0,
                  y: reduced ? 0 : 4,
                  scale: reduced ? 1 : 0.992,
                  transition: { duration: reduced ? 0 : 0.12, ease: easeOut },
                }}
                transition={{ duration: reduced ? 0 : 0.2, ease: easeOut }}
              >
                <header className="dialog-header">
                  <div>
                    <DialogPrimitive.Title>{title}</DialogPrimitive.Title>
                    <DialogPrimitive.Description
                      className={description ? "dialog-description" : "sr-only"}
                    >
                      {description ?? title}
                    </DialogPrimitive.Description>
                  </div>
                  {headerActions ? <div className="dialog-header-actions">{headerActions}{closeButton}</div> : closeButton}
                </header>
                {children}
              </motion.section>
            </DialogPrimitive.Content>
          </DialogPrimitive.Portal>
        )}
      </AnimatePresence>
    </DialogPrimitive.Root>
  )
}
