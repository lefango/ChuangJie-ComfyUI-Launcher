import { useEffect, useRef, useState, type ReactNode } from "react"
import { Input } from "../../components/ui/input"
import { subscribe } from "../../bridge/client"
import { getLauncherState } from "../../state/launcher"

// Only an acknowledgement for the unchanged submitted revision can finish an edit.
export function DraftInput({ value, onCommit, profileId, id, label, multiline = false, ...props }: {
  value: string; onCommit?: (value: string, editId: string) => boolean | void; profileId?: string | null; id?: string; label?: string; multiline?: boolean
  placeholder?: string; disabled?: boolean; type?: string; list?: string; "data-setting"?: string
}) {
  const [draft, setDraft] = useState(value)
  const dirty = useRef(false)
  const editing = useRef(false)
  const revision = useRef(0)
  const savedValue = useRef(value)
  const submitted = useRef<{ editId: string; revision: number; value: string } | null>(null)
  useEffect(() => {
    savedValue.current = value
    if (!dirty.current && !editing.current) setDraft(value)
  }, [value])
  useEffect(() => subscribe(message => {
    if (message.type === "snapshot" && profileId !== undefined && message.state && "currentProfileId" in message.state && message.state.currentProfileId !== profileId) {
      submitted.current = null
    }
    if (profileId !== undefined && profileId !== getLauncherState().currentProfileId) return
    if (message.type === "launchSettingsReset" && profileId !== undefined && message.profileId === profileId) {
      const resetValue = getLauncherState().launch[props["data-setting"] ?? ""]
      const normalized = Array.isArray(resetValue) ? resetValue.join("\n") : String(resetValue ?? "")
      submitted.current = null
      revision.current += 1
      savedValue.current = normalized
      dirty.current = false
      setDraft(normalized)
      return
    }
    const pending = submitted.current
    if (message.type === "settingRejected" && pending?.editId === message.editId) { submitted.current = null; return }
    if (message.type !== "settingSaved" || !pending || message.editId !== pending.editId || typeof message.value !== "string") return
    submitted.current = null
    savedValue.current = message.value
    if (revision.current !== pending.revision) return
    dirty.current = false
    setDraft(message.value)
  }), [profileId, props["data-setting"]])
  const common = {
    id, "aria-label": label, value: draft, ...props,
    onFocus: () => { editing.current = true },
    onChange: (event: React.ChangeEvent<HTMLInputElement | HTMLTextAreaElement>) => {
      revision.current += 1
      dirty.current = true
      setDraft(event.target.value)
    },
    onBlur: () => {
      editing.current = false
      if (!dirty.current || !onCommit || submitted.current?.value === draft) return
      if (!submitted.current && draft === savedValue.current) {
        dirty.current = false
        return
      }
      const editId = crypto.randomUUID()
      submitted.current = { editId, revision: revision.current, value: draft }
      if (onCommit(draft, editId) === false) submitted.current = null
    },
  }
  return multiline ? <textarea className="form-textarea" {...common} rows={5} /> : <Input {...common} />
}
export function SettingsRow({ title, description, extra, children }: { title: string; description: string; extra?: ReactNode; children: ReactNode }) {
  return <div className="settings-row"><div className="settings-row-copy"><strong>{title}</strong><small>{description}</small>{extra}</div><div className="settings-control">{children}</div></div>
}
export function Field({ label, children }: { label: string; children: ReactNode }) { return <label className="launcher-field"><span>{label}</span>{children}</label> }
export function Section({ title, children }: { title: string; children: ReactNode }) { return <div className="content-card"><h2>{title}</h2>{children}</div> }
export function Banner({ title, description }: { title: string; description: string }) { return <div className="banner"><h1>{title}</h1><p>{description}</p></div> }
