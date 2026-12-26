import { motion } from "motion/react"
import { Search, SearchX } from "lucide-react"
import { Input } from "../../components/ui/input"
import { useReducedMotion } from "../../components/useMotionPreference"

export function LibraryTools({ label, placeholder, query, search, tabs, value, select }: {
  label: string
  placeholder: string
  query: string
  search: (text: string) => void
  tabs: readonly string[]
  value: string
  select: (tab: string) => void
}) {
  const reduced = useReducedMotion()
  return <div className="library-tools">
    <div className="library-tabs" role="group" aria-label={label + "范围"}>
      {tabs.map(tab => <button key={tab} type="button" aria-pressed={value === tab} onClick={() => select(tab)}>
        {tab}
        {tab === value && <motion.span layoutId={label + "选中线"} transition={reduced ? { duration: 0 } : { type: "spring", stiffness: 450, damping: 35 }} />}
      </button>)}
    </div>
    <div className="search-field">
      <Search size={16} />
      <Input type="search" aria-label={label} placeholder={placeholder} autoComplete="off" maxLength={200}
        value={query} onChange={event => search(event.target.value)} />
    </div>
  </div>
}

export function EmptyLibrary({ message, reset }: { message: string; reset?: () => void }) {
  return <div className="library-empty" role="status">
    <SearchX size={32} strokeWidth={1.4} />
    <p>{message}</p>
    {reset && <button type="button" onClick={reset}>清除搜索</button>}
  </div>
}
