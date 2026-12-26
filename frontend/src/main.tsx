import { StrictMode } from "react"
import { createRoot } from "react-dom/client"
import { App } from "./App"
import "./styles.css"
import "./studio.css"
import { applyTheme } from "./state/launcher"

if (window.launcherNativeWindowFrame) document.documentElement.dataset.windowFrame = "native"
let startupTheme = window.launcherInitialTheme
if (!startupTheme) { try { startupTheme = localStorage.getItem("chuangjie-launcher-theme") ?? "gold" } catch { startupTheme = "gold" } }
applyTheme(startupTheme)

createRoot(document.getElementById("root")!).render(
  <StrictMode>
    <App />
  </StrictMode>,
)
