import { sendCommand, subscribe } from "../../bridge/client"

export type OutputImage = {
  name: string
  relativePath: string
  updatedAt: string
  size: number
  url: string
  kind?: "image" | "video"
  mimeType?: string
}

type OutputResult = { images: OutputImage[]; rootPath: string }

export function requestOutputs(operation = "list") {
  return new Promise<OutputResult>((resolve, reject) => {
    const requestId = crypto.randomUUID()
    const timer = globalThis.setTimeout(() => {
      stop()
      reject(new Error("输出图片尚未返回结果，请稍后刷新。"))
    }, 5_000)
    const stop = subscribe(message => {
      if (message.type !== "output.result" || message.requestId !== requestId) return
      globalThis.clearTimeout(timer)
      stop()
      if (!message.ok) { reject(new Error(String(message.error || "输出图片读取失败。"))); return }
      const images = Array.isArray(message.images) ? message.images as OutputImage[] : []
      resolve({ images, rootPath: String(message.rootPath ?? "") })
    })
    try {
      if (sendCommand("output.request", { requestId, operation })) return
      globalThis.clearTimeout(timer)
      stop()
      reject(new Error("请在创界启动器中查看 ComfyUI 输出图片。"))
    } catch (error) {
      globalThis.clearTimeout(timer)
      stop()
      reject(error)
    }
  })
}


