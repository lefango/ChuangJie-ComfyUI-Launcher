export interface Identity {
  comfyPath: string; userDirectory: string; userId: string; libraryPath: string
  roots: string[]; capabilities?: { crossProcessLock?: boolean; [key: string]: unknown }
  [key: string]: unknown
}
export interface LibraryRecord {
  id: string; name: string; revision: number; file?: string; scope?: string
  parent?: string | null; cover?: string | null; notes?: string; trigger?: string
  categories?: string[]; missing?: boolean; legacy?: boolean
  strength_model?: number; strength_clip?: number
  [key: string]: unknown
}
export type Kind = 'lora' | 'category'
export type Values = { name: string; cover: string | null; [key: string]: unknown }
export interface Context { epoch: number; environmentId: string; identity: string }
export interface Editor {
  kind: Kind; base: LibraryRecord; values: Values; coverData: string | null
  editedFields: string[]; refreshBeforeSave: boolean
  key: string; context: Context; saving: boolean; coverBusy: boolean; reading: boolean
  message: string
  relink: { query: string; offset: number; limit: number; total: number; version: number; busy: boolean; items: LibraryRecord[]; message: string } | null
}
export interface OrganizePlan {
  items: { file: string; source?: string; target?: string; status: string; error?: string; companions?: string[]; preserved?: string[]; text_updates?: string[] }[]
  token: string | null
}
export interface View {
  environmentId: string; identity: Identity | null; connected: boolean; mode: string; status: string
  writeMessage: string; categories: LibraryRecord[]; items: LibraryRecord[]; total: number; offset: number; limit: number
  filter: 'uncategorized' | 'categories'; categoryId: string; query: string; requestBusy: boolean
  editor: Editor | null; confirmDelete: boolean
  organize: { plan: OrganizePlan | null; context: Context; busy: boolean; uncertain: boolean; message: string } | null
  hostBlocked: boolean
}
