import type { DragEvent } from 'react'
import { receive } from '../../bridge/client'
import type { LibraryScope, LoraController } from '../lora/controller'

export function modelDrop(controller: LoraController, scope: LibraryScope, blocked: boolean) {
  return {
    onDragOver(event: DragEvent) {
      if (!event.dataTransfer.types.some(t => t === 'Files' || t === 'application/x-chuangjie-model')) return
      event.preventDefault()
      event.dataTransfer.dropEffect = blocked || !controller.canWrite() ? 'none' : 'move'
    },
    onDrop(event: DragEvent) {
      const card = event.dataTransfer.getData('application/x-chuangjie-model')
      if (card) {
        event.preventDefault()
        const view = controller.getSnapshot()
        const category = (event.target as Element).closest<HTMLElement>('[data-drop-category]')?.dataset.dropCategory
        const record = view.items.find(item => item.file === card && !item.missing && !item.ambiguous)
        if (!blocked && controller.canWrite() && record && category && !view.editor && !record.categories?.includes(category)) {
          controller.openEditor('lora', record)
          controller.updateValues({ categories: [category] })
          void controller.save()
        }
        return
      }
      if (!event.dataTransfer.types.includes('Files')) return
      event.preventDefault()
      event.stopPropagation()
      const view = controller.getSnapshot()
      if (blocked || !controller.canWrite() || view.editor) {
        receive({ type: 'toast', message: '请先关闭编辑框、停止环境并等待资料库连接。' })
        return
      }
      const bridge = window.chrome?.webview
      if (!bridge?.postMessageWithAdditionalObjects) {
        receive({ type: 'toast', message: '当前浏览器不支持移动文件，请在启动器中操作。' })
        return
      }
      const category = (event.target as Element).closest<HTMLElement>('[data-drop-category]')?.dataset.dropCategory ?? view.categoryId
      bridge.postMessageWithAdditionalObjects({ command: 'models.move', payload: {
        environmentId: view.environmentId, expectedIdentity: view.identity, scope, category
      } }, Array.from(event.dataTransfer.files))
    }
  }
}
