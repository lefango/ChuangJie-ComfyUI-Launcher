import { Check, ChevronDown, Palette } from "lucide-react"
import { DropdownMenu } from "radix-ui"
import { sendCommand } from "../bridge/client"
import { normalizeTheme, themeNames } from "../bridge/contracts"
import { applyTheme } from "../state/launcher"

function changeTheme(theme: string) {
  const next = normalizeTheme(theme)
  applyTheme(next)
  if (window.chrome?.webview) sendCommand("settings.setTheme", { theme: next })
}

export function ThemePicker({ theme, id }: { theme: string; id: string }) {
  const selected = normalizeTheme(theme)
  return <DropdownMenu.Root modal={false}>
    <DropdownMenu.Trigger id={id} className="skin-trigger" aria-label={"切换主题，当前" + themeNames[selected]} data-current-theme={selected}>
      <Palette size={17} /><span>{themeNames[selected]}</span><ChevronDown size={14} />
    </DropdownMenu.Trigger>
    <DropdownMenu.Portal>
      <DropdownMenu.Content className="skin-menu" align="end" sideOffset={10} collisionPadding={10}>
        <DropdownMenu.Label>界面主题</DropdownMenu.Label>
        <DropdownMenu.RadioGroup value={selected} onValueChange={changeTheme}>
          {Object.entries(themeNames).map(([key, name]) => (
            <DropdownMenu.RadioItem value={key} key={key} data-theme-choice={key}>
              <img src={"./scenery/" + key + ".webp"} alt="" />
              <span>{name}<DropdownMenu.ItemIndicator><Check size={15} /></DropdownMenu.ItemIndicator></span>
            </DropdownMenu.RadioItem>
          ))}
        </DropdownMenu.RadioGroup>
      </DropdownMenu.Content>
    </DropdownMenu.Portal>
  </DropdownMenu.Root>
}
