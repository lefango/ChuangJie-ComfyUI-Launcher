import type { PageProps } from "./model"
import { ComponentPage } from "./ComponentPage"
import { KernelPage } from "./KernelPage"
import { PluginsPage } from "./PluginsPage"
import "./versions.css"

// The shell mounts one instance per route and owns page-{route}, active,
// hidden and inert. Never nest or duplicate those boundaries here.
export function VersionPage({ route, state, notify, navigate }: PageProps & { route: string; navigate?: (route: string) => void }) {
  if (route === "versions") return <KernelPage state={state} notify={notify} navigate={navigate} />
  if (route === "plugins") return <PluginsPage state={state} notify={notify} />
  if (route === "python" || route === "torch" || route === "packages" || route === "git") return <ComponentPage component={route} state={state} notify={notify} />
  return null
}
