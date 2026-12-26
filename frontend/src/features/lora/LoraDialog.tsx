import { useLayoutEffect, useRef, type ReactNode, type RefObject } from 'react'
import { AnimatePresence, motion } from 'motion/react'
import { Dialog } from 'radix-ui'
import { X } from 'lucide-react'
import { easeOut } from '../../components/motion'
import { useReducedMotion } from '../../components/useMotionPreference'

// Local adapter preserves the legacy dialog IDs without changing the shared
// sample component. Radix owns modality/focus; Motion owns visual presence.
export function LoraDialog({ id, open, title, description, busy, className = '', returnFocus, onClose, children }: {
  id: string; open: boolean; title: string; description?: string; busy: boolean
  className?: string; returnFocus: RefObject<HTMLElement | null>; onClose: () => void; children: ReactNode
}) {
  const reduced = useReducedMotion()
  const panel = useRef<HTMLElement>(null)
  useLayoutEffect(() => { if (panel.current) panel.current.inert = !open }, [open])
  return <Dialog.Root open={open} onOpenChange={next => { if (!next && !busy) onClose() }}>
    <AnimatePresence>
      {open && <Dialog.Portal forceMount>
        <Dialog.Overlay forceMount asChild>
          <motion.div className={`dialog-overlay lora-live-overlay ${className.includes('confirm-dialog') ? 'lora-confirm-overlay' : ''}`}
            initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }} transition={{ duration: reduced ? 0 : .12 }} />
        </Dialog.Overlay>
        <Dialog.Content id={id} forceMount asChild
          onCloseAutoFocus={event => {
            event.preventDefault()
            const target = returnFocus.current
            if (target?.isConnected && !target.closest('[hidden], [inert]')) target.focus({ preventScroll: true })
          }}
          onEscapeKeyDown={event => { if (busy) event.preventDefault() }}
          onPointerDownOutside={event => { if (busy) event.preventDefault() }}>
          <motion.section ref={panel} className={`dialog-panel lora-live-dialog ${className}`}
            inert={!open || undefined} aria-busy={busy}
            initial={{ opacity: 0, y: reduced ? 0 : 6, scale: reduced ? 1 : .985 }}
            animate={{ opacity: 1, y: 0, scale: 1 }}
            exit={{ opacity: 0, y: reduced ? 0 : 4, scale: reduced ? 1 : .992 }}
            transition={{ duration: reduced ? 0 : .16, ease: easeOut }}>
            <header className="dialog-header">
              <div><Dialog.Title>{title}</Dialog.Title><Dialog.Description className={description ? 'dialog-description' : 'sr-only'}>{description || title}</Dialog.Description></div>
              <Dialog.Close className="icon-button" aria-label="关闭" disabled={busy}><X size={18} /></Dialog.Close>
            </header>
            {children}
          </motion.section>
        </Dialog.Content>
      </Dialog.Portal>}
    </AnimatePresence>
  </Dialog.Root>
}
