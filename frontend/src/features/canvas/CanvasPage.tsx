import { useEffect, useRef, useState } from "react"
import { ExternalLink, LoaderCircle, Maximize2, Move, Sparkles, Workflow, ZoomIn, ZoomOut } from "lucide-react"
import { sendCommand, subscribe } from "../../bridge/client"
import type { HostMessage, LauncherState } from "../../bridge/contracts"
import { Button } from "../../components/ui/button"
import { TelaVideoPanel } from "./TelaVideoPanel"
import "./canvas.css"

function localComfyUrl(value: string | null) {
  if (!value) return null
  try {
    const url = new URL(value)
    const host = url.hostname.toLowerCase()
    if (url.protocol !== "http:" || url.username || url.password || !["127.0.0.1", "localhost"].includes(host)) return null
    return url.href
  } catch { return null }
}

function ComfyCanvasPage({ state }: { state: LauncherState }) {
  const url = state.running ? localComfyUrl(state.comfyAddress) : null
  const starting = state.launchState === "Starting"
  const canStart = !!state.environment && !state.taskBusy && !state.running && !starting && state.launchState !== "Stopping"
  if (url) return <div className="canvas-page" aria-label="ComfyUI 画布">
    <iframe id="comfyCanvas" className="canvas-frame" src={url} title="ComfyUI 原版界面" referrerPolicy="no-referrer" allow="fullscreen; local-network-access" />
  </div>

  const heading = starting ? "正在启动 ComfyUI" : state.running ? "无法在内置画布打开" : "ComfyUI 尚未运行"
  const message = state.running
    ? "当前地址无法在内置画布中加载，可以改用浏览器打开。"
    : state.environment ? "启动后，原版 ComfyUI 界面会显示在这里。" : "请先添加或创建 ComfyUI 环境，再启动画布。"

  return <section className="canvas-page canvas-empty" aria-label="ComfyUI 画布">
    <div className="canvas-empty-content">
      <div className="canvas-empty-icon" aria-hidden="true">{starting ? <LoaderCircle className="spinner" /> : <Workflow />}</div>
      <h1>{heading}</h1>
      <p>{message}</p>
      <div className="canvas-empty-actions">
        {!state.running && <Button id="canvasStart" data-command="launcher.start" disabled={!canStart} onClick={() => sendCommand("launcher.start")}>
          {starting ? "正在启动" : "启动 ComfyUI"}
        </Button>}
        {state.running && <Button id="canvasOpenBrowser" variant="outline" data-command="launcher.openComfy" onClick={() => sendCommand("launcher.openComfy")}>
          <ExternalLink size={16} />用浏览器打开
        </Button>}
      </div>
      {state.status && !state.running && !starting && <p className="canvas-status" role="status">{state.status}</p>}
    </div>
  </section>
}

type InfiniteCanvasCamera = { x: number; y: number; zoom: number }

const minimumCanvasZoom = 0.2
const maximumCanvasZoom = 4

function clampCanvasZoom(zoom: number) {
  return Math.max(minimumCanvasZoom, Math.min(maximumCanvasZoom, zoom))
}

function InfiniteCanvasPage() {
  const viewport = useRef<HTMLDivElement>(null)
  const background = useRef<HTMLDivElement>(null)
  const rippleLayer = useRef<HTMLDivElement>(null)
  const zoomText = useRef<HTMLSpanElement>(null)
  const camera = useRef<InfiniteCanvasCamera>({ x: 0, y: 0, zoom: 1 })
  const pendingCamera = useRef<InfiniteCanvasCamera | null>(null)
  const frame = useRef<number | null>(null)
  const pointerFrame = useRef<number | null>(null)
  const drawCamera = useRef<(next: InfiniteCanvasCamera) => void>(() => undefined)
  const scheduleCamera = useRef<(next: InfiniteCanvasCamera) => void>(() => undefined)

  useEffect(() => {
    const area = viewport.current
    const dots = background.current
    const ripples = rippleLayer.current
    if (!area || !dots || !ripples) return
    const activeArea = area as HTMLDivElement
    const activeRipples = ripples as HTMLDivElement
    const finePointer = window.matchMedia("(hover: hover) and (pointer: fine) and (min-width: 621px)")
    const prefersReducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)")
    const rippleNodes: HTMLElement[] = []
    const rippleTimers = new Map<HTMLElement, number>()
    let pendingPointer: { x: number; y: number } | null = null
    let lastRippleAt = -Infinity

    function removeRipple(ripple: HTMLElement) {
      const timer = rippleTimers.get(ripple)
      if (timer !== undefined) window.clearTimeout(timer)
      rippleTimers.delete(ripple)
      const index = rippleNodes.indexOf(ripple)
      if (index !== -1) rippleNodes.splice(index, 1)
      ripple.remove()
    }

    function clearRipples() {
      while (rippleNodes.length) removeRipple(rippleNodes[rippleNodes.length - 1])
      activeArea.style.setProperty("--infinite-canvas-pointer-opacity", "0")
      pendingPointer = null
      if (pointerFrame.current !== null) {
        cancelAnimationFrame(pointerFrame.current)
        pointerFrame.current = null
      }
    }

    function drawPointer() {
      pointerFrame.current = null
      const next = pendingPointer
      pendingPointer = null
      if (!next) return
      activeArea.style.setProperty("--infinite-canvas-pointer-x", next.x + "px")
      activeArea.style.setProperty("--infinite-canvas-pointer-y", next.y + "px")
      activeArea.style.setProperty("--infinite-canvas-pointer-opacity", "1")
    }

    function schedulePointer(next: { x: number; y: number }) {
      pendingPointer = next
      if (pointerFrame.current !== null) return
      pointerFrame.current = requestAnimationFrame(drawPointer)
    }

    function emitRipple(x: number, y: number, now: number) {
      if (!finePointer.matches || prefersReducedMotion.matches || now - lastRippleAt < 88) return
      lastRippleAt = now
      const ripple = document.createElement("span")
      ripple.className = "infinite-canvas-ripple"
      ripple.style.left = x + "px"
      ripple.style.top = y + "px"
      ripple.addEventListener("animationend", () => removeRipple(ripple), { once: true })
      activeRipples.append(ripple)
      rippleNodes.push(ripple)
      while (rippleNodes.length > 4) removeRipple(rippleNodes[0])
      rippleTimers.set(ripple, window.setTimeout(() => removeRipple(ripple), 720))
    }

    function clearPointerVisuals() {
      clearRipples()
      activeArea.style.setProperty("--infinite-canvas-pointer-opacity", "0")
    }

    function trackPointer(event: PointerEvent) {
      if (!finePointer.matches || event.pointerType !== "mouse") return
      const bounds = activeArea.getBoundingClientRect()
      const x = event.clientX - bounds.left
      const y = event.clientY - bounds.top
      schedulePointer({ x, y })
      emitRipple(x, y, performance.now())
    }

    function draw(next: InfiniteCanvasCamera) {
      camera.current = next
      const dotSpacing = 48 * next.zoom
      const dotOffsetX = ((next.x % dotSpacing) + dotSpacing) % dotSpacing
      const dotOffsetY = ((next.y % dotSpacing) + dotSpacing) % dotSpacing
      activeArea.style.setProperty("--infinite-canvas-grid-size", dotSpacing + "px")
      activeArea.style.setProperty("--infinite-canvas-grid-x", dotOffsetX + "px")
      activeArea.style.setProperty("--infinite-canvas-grid-y", dotOffsetY + "px")
      activeArea.dataset.zoom = next.zoom.toFixed(5)
      activeArea.dataset.offsetX = next.x.toFixed(4)
      activeArea.dataset.offsetY = next.y.toFixed(4)
      if (zoomText.current) zoomText.current.textContent = Math.round(next.zoom * 100) + "%"
    }

    function schedule(next: InfiniteCanvasCamera) {
      pendingCamera.current = next
      if (frame.current !== null) return
      frame.current = requestAnimationFrame(() => {
        frame.current = null
        const queued = pendingCamera.current
        pendingCamera.current = null
        if (queued) draw(queued)
      })
    }

    function onWheel(event: WheelEvent) {
      event.preventDefault()
      const bounds = activeArea.getBoundingClientRect()
      const previous = pendingCamera.current ?? camera.current
      const modeFactor = event.deltaMode === WheelEvent.DOM_DELTA_LINE ? 16 : event.deltaMode === WheelEvent.DOM_DELTA_PAGE ? bounds.height : 1
      const delta = Math.max(-180, Math.min(180, event.deltaY * modeFactor))
      const zoom = clampCanvasZoom(previous.zoom * Math.exp(-delta * 0.001))
      const ratio = zoom / previous.zoom
      const anchorX = event.clientX - bounds.left
      const anchorY = event.clientY - bounds.top
      schedule({
        x: anchorX - (anchorX - previous.x) * ratio,
        y: anchorY - (anchorY - previous.y) * ratio,
        zoom,
      })
    }

    let drag: { pointerId: number; x: number; y: number; originX: number; originY: number } | null = null

    function onPointerDown(event: PointerEvent) {
      if (!event.isPrimary || event.button !== 0 || (event.target instanceof Element && event.target.closest("button"))) return
      drag = { pointerId: event.pointerId, x: event.clientX, y: event.clientY, originX: camera.current.x, originY: camera.current.y }
      activeArea.setPointerCapture(event.pointerId)
      activeArea.classList.add("is-panning")
      event.preventDefault()
    }

    function onPointerMove(event: PointerEvent) {
      if (drag && event.pointerId === drag.pointerId) {
        const previous = pendingCamera.current ?? camera.current
        schedule({
          ...previous,
          x: drag.originX + event.clientX - drag.x,
          y: drag.originY + event.clientY - drag.y,
        })
      }
      trackPointer(event)
    }

    function finishDrag(event: PointerEvent) {
      if (!drag || event.pointerId !== drag.pointerId) return
      drag = null
      activeArea.classList.remove("is-panning")
    }

    drawCamera.current = draw
    scheduleCamera.current = schedule
    draw(camera.current)
    clearPointerVisuals()
    activeArea.addEventListener("wheel", onWheel, { passive: false })
    activeArea.addEventListener("pointerdown", onPointerDown)
    activeArea.addEventListener("pointermove", onPointerMove)
    activeArea.addEventListener("pointerup", finishDrag)
    activeArea.addEventListener("pointercancel", finishDrag)
    activeArea.addEventListener("lostpointercapture", finishDrag)
    activeArea.addEventListener("pointerleave", clearPointerVisuals)
    const onPageHide = () => clearPointerVisuals()
    const onThemeChange = () => clearPointerVisuals()
    window.addEventListener("pagehide", onPageHide)
    const themeObserver = new MutationObserver(onThemeChange)
    themeObserver.observe(document.documentElement, { attributes: true, attributeFilter: ["data-theme"] })
    return () => {
      activeArea.removeEventListener("wheel", onWheel)
      activeArea.removeEventListener("pointerdown", onPointerDown)
      activeArea.removeEventListener("pointermove", onPointerMove)
      activeArea.removeEventListener("pointerup", finishDrag)
      activeArea.removeEventListener("pointercancel", finishDrag)
      activeArea.removeEventListener("lostpointercapture", finishDrag)
      activeArea.removeEventListener("pointerleave", clearPointerVisuals)
      window.removeEventListener("pagehide", onPageHide)
      themeObserver.disconnect()
      activeArea.classList.remove("is-panning")
      clearPointerVisuals()
      if (frame.current !== null) cancelAnimationFrame(frame.current)
      frame.current = null
      pendingCamera.current = null
      if (pointerFrame.current !== null) cancelAnimationFrame(pointerFrame.current)
      pointerFrame.current = null
      drawCamera.current = () => undefined
      scheduleCamera.current = () => undefined
    }
  }, [])

  function magnify(factor: number) {
    const area = viewport.current
    if (!area) return
    const bounds = area.getBoundingClientRect()
    const previous = pendingCamera.current ?? camera.current
    const zoom = clampCanvasZoom(previous.zoom * factor)
    const ratio = zoom / previous.zoom
    const anchorX = bounds.width / 2
    const anchorY = bounds.height / 2
    scheduleCamera.current({
      x: anchorX - (anchorX - previous.x) * ratio,
      y: anchorY - (anchorY - previous.y) * ratio,
      zoom,
    })
  }

  function resetView() {
    const area = viewport.current
    const dots = background.current
    if (!area || !dots) return
    if (frame.current !== null) cancelAnimationFrame(frame.current)
    frame.current = null
    pendingCamera.current = null
    drawCamera.current({ x: 0, y: 0, zoom: 1 })
  }

  return <main className="infinite-canvas" aria-label="无限画布空白视图">
    <div ref={viewport} className="infinite-canvas-viewport" data-testid="infinite-canvas-viewport" data-zoom="1.00000" data-offset-x="0.0000" data-offset-y="0.0000" aria-label="无限画布，可拖动或滚轮缩放" tabIndex={0}>
      <div ref={background} className="infinite-canvas-background" aria-hidden="true" />
      <div ref={rippleLayer} className="infinite-canvas-ripple-layer" aria-hidden="true"><span className="infinite-canvas-pointer-glow" /></div>
      <div className="infinite-canvas-controls" role="toolbar" aria-label="画布视图">
        <button type="button" aria-label="缩小" title="缩小" onClick={() => magnify(0.8)}><ZoomOut size={16} /></button>
        <span ref={zoomText} className="infinite-canvas-zoom" aria-live="off">100%</span>
        <button type="button" aria-label="放大" title="放大" onClick={() => magnify(1.25)}><ZoomIn size={16} /></button>
        <button type="button" aria-label="重置视图" title="重置视图" onClick={resetView}><Maximize2 size={15} /></button>
      </div>
      <div className="infinite-canvas-hint" aria-hidden="true"><Move size={13} />左键拖动 · 滚轮缩放</div>
    </div>
  </main>
}

export function CanvasPage({ state, active = false, notify = () => {} }: { state: LauncherState; active?: boolean; notify?: (message: string) => void }) {
  const [tab, setTab] = useState<"tela" | "comfy" | "infinite">("tela")
  useEffect(() => subscribe((message: HostMessage) => {
    if (message.type === "canvas.select" && message.tab === "comfy") setTab("comfy")
    if (message.type === "canvas.select" && message.tab === "tela") setTab("tela")
  }), [])
  return <div className="canvas-hub" aria-label="工作画布">
    <nav className="canvas-hub-tabs" role="tablist" aria-label="工作画布类型">
      <button type="button" role="tab" aria-label="Tela 视频" aria-selected={tab === "tela"} className={tab === "tela" ? "selected" : ""} onClick={() => setTab("tela")}><Sparkles size={15} /><span><strong>Tela 视频</strong><small>参考生成</small></span></button>
      <button type="button" role="tab" aria-label="ComfyUI 原版画布" aria-selected={tab === "comfy"} className={tab === "comfy" ? "selected" : ""} onClick={() => setTab("comfy")}><Workflow size={15} /><span><strong>ComfyUI</strong><small>原版画布</small></span></button>
      <button type="button" role="tab" aria-label="无限画布" data-canvas-tab="infinite" aria-selected={tab === "infinite"} className={tab === "infinite" ? "selected" : ""} onClick={() => setTab("infinite")}><Move size={15} /><span><strong>无限画布</strong><small>空白画布</small></span></button>
    </nav>
    <div className="canvas-hub-body">
      <div className="canvas-tela-surface" hidden={tab !== "tela"}><TelaVideoPanel notify={notify} tela={state.tela} active={active && tab === "tela"} /></div>
      {tab === "comfy" && <ComfyCanvasPage state={state} />}
      {tab === "infinite" && <InfiniteCanvasPage />}
    </div>
  </div>
}

