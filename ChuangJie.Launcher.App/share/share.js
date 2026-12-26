const element = id => document.getElementById(id)
const dialog = element("passwordDialog")
const passwordForm = dialog.querySelector("form")
const selected = new Set()
let catalog
let folder = ""
let pendingDownload
let viewKey = ""
let busy = false
let ended = false
let activeTransfer
let pendingSave

function node(tag, className, text) {
  const entry = document.createElement(tag)
  if (className) entry.className = className
  if (text !== undefined) entry.textContent = text
  return entry
}

function button(text, action, className) {
  const control = node("button", className, text)
  control.type = "button"
  control.addEventListener("click", action)
  return control
}

function setStatus(text) {
  element("status").textContent = text
}

function updateActions() {
  element("downloadSelected").disabled = busy || selected.size === 0
  element("downloadAll").disabled = busy || !catalog?.materials.some(item => item.cover)
}

function preview(item, isFolder) {
  const query = new URLSearchParams({ id:item.id, folder:String(isFolder), version:item.updatedAt ?? catalog.revision })
  const content = node("img")
  content.alt = ""
  content.loading = "lazy"
  content.draggable = false
  content.src = `preview?${query}`
  content.addEventListener("error", () => content.replaceWith(node("span", "", "封面不可用")))
  return content
}

function render() {
  const categories = new Map(catalog.categories.map(item => [item.id, item]))
  const files = new Set(catalog.materials.filter(item => item.cover).map(item => item.id))
  for (const id of selected) if (!files.has(id)) selected.delete(id)
  const current = categories.get(folder)
  if (!current) folder = ""
  element("back").hidden = !current
  element("category").textContent = current?.name ?? ""
  element("note").textContent = catalog.note
  element("note").hidden = !catalog.note
  const grid = element("cards")
  const sorted = entries => entries.sort((left,right) => left.name.localeCompare(right.name,"zh-CN"))
  const cards = []
  for (const item of sorted(catalog.categories.filter(item => item.parent === folder))) {
    const card = node("article","materials-category-card")
    const open = () => { folder = item.id; render() }
    const cover = button("",open,"category-cover")
    cover.setAttribute("aria-label",`进入分类：${item.name}`)
    cover.append(item.cover ? preview(item,true) : node("span","","分类"))
    card.append(cover,button(item.name,open,"category-name"))
    cards.push(card)
  }
  for (const item of sorted(catalog.materials.filter(item => !folder || item.categoryId === folder))) {
    const card = node("article","materials-card")
    const cover = node("div","card-cover")
    cover.append(item.cover ? preview(item,false) : node("span","","无封面"))
    const copy = node("div","card-copy")
    copy.append(node("strong","",item.name))
    if (categories.has(item.categoryId)) copy.append(node("small","",categories.get(item.categoryId).name))
    if (item.note) {
      const details = node("details")
      details.append(node("summary","","提示词"),node("p","",item.note))
      copy.append(details)
    }
    if (item.cover) {
      const label = node("label","select-file")
      const check = node("input")
      check.type = "checkbox"
      check.checked = selected.has(item.id)
      check.setAttribute("aria-label",`选择 ${item.name}`)
      check.addEventListener("change",() => {
        if (check.checked) selected.add(item.id)
        else selected.delete(item.id)
        updateActions()
      })
      label.append(check,document.createTextNode("选择"))
      copy.append(label,button("下载",() => requestDownload({ id:item.id })))
    }
    card.append(cover,copy)
    cards.push(card)
  }
  grid.replaceChildren(...cards)
  element("gallery").hidden = false
  if (!busy && !pendingSave) setStatus(cards.length ? "" : "当前没有共享素材。")
  updateActions()
}

function endShare() {
  ended = true
  activeTransfer?.abort()
  discardPendingSave()
  element("remaining").textContent = ""
  element("gallery").hidden = true
  element("note").hidden = true
  if (dialog.open) dialog.close()
  setStatus("分享已过期、取消或不存在。")
}

async function refresh() {
  if (ended) return
  try {
    const response = await fetch("catalog")
    if (response.status === 404) { endShare(); return }
    if (!response.ok) throw new Error()
    const next = await response.json()
    const key = JSON.stringify([next.note,next.revision,next.categories.map(item => item.id),next.materials.map(item => item.id)])
    catalog = next
    if (key !== viewKey) {
      viewKey = key
      render()
    }
    tick()
  } catch {
    if (!busy && !pendingSave) setStatus("暂时无法连接分享服务，正在重试。")
  } finally {
    if (!ended) setTimeout(refresh,10_000)
  }
}

function tick() {
  if (!catalog || ended) return
  const seconds = Math.max(0,Math.ceil((Date.parse(catalog.expiresAt) - Date.now()) / 1000))
  const hours = Math.floor(seconds / 3600)
  const minutes = Math.floor(seconds / 60) % 60
  element("remaining").textContent = seconds ? `剩余 ${hours ? `${hours} 小时 ` : ""}${minutes} 分 ${seconds % 60} 秒` : "分享已到期"
}

const headers = { "Content-Type":"application/json", "X-Share-Request":"1" }
const mebibyte = 1024 * 1024
const maxConnections = 10
const parallelThreshold = 16 * mebibyte
const timedSignal = (signal, milliseconds) => AbortSignal.any([signal, AbortSignal.timeout(milliseconds)])

function requestDownload(download) {
  if (!catalog || busy || ended) return
  if (catalog.unlocked) void sendDownload(download)
  else {
    pendingDownload = download
    element("passwordError").hidden = true
    element("password").value = ""
    dialog.showModal()
    element("password").focus()
  }
}

function nativeDownload(url) {
  const link = node("a")
  link.href = url
  link.download = ""
  document.body.append(link)
  link.click()
  link.remove()
}

async function readPart(url, lane, grant, unavailable, start, end, size, tag, signal) {
  for (let retry = 0; ; retry++) {
    let response
    const relay = lane && !unavailable.has(lane) ? lane : null
    try {
      const rangeHeaders = { Range:`bytes=${start}-${end}`, "If-Match":tag }
      if (relay) rangeHeaders["X-Share-Relay-Grant"] = grant
      response = await fetch(relay ?? url, {
        headers:rangeHeaders, credentials:relay ? "omit" : "same-origin", redirect:"error",
        signal:timedSignal(signal,relay ? 45_000 : 300_000)
      })
      if (response.status === 206 && response.headers.get("ETag") === tag &&
          response.headers.get("Content-Range") === `bytes ${start}-${end}/${size}`) {
        const bytes = await response.arrayBuffer()
        if (bytes.byteLength === end - start + 1) return bytes
      } else if (!relay && ![408, 429].includes(response.status) && response.status < 500) {
        await response.body?.cancel().catch(() => {})
        break
      }
    } catch (error) {
      if (signal.aborted) throw error
    }
    await response?.body?.cancel().catch(() => {})
    if (relay) {
      unavailable.add(relay)
      continue
    }
    if (retry === 2) break
    await new Promise(resolve => setTimeout(resolve, 500 * (retry + 1)))
  }
  throw new Error("无法读取文件分段")
}

async function saveParts(url, { size, tag, suggestedName, relays = [], grant }) {
  const target = await window.showSaveFilePicker({ suggestedName })
  if (ended) return
  const transfer = new AbortController()
  activeTransfer = transfer
  let file
  let next = 0
  let completed = 0
  const partSize = Math.min(8 * mebibyte, Math.ceil(size / maxConnections))
  const unavailable = new Set()
  const lanes = [null, ...relays]
  try {
    file = await target.createWritable()
    setStatus("正在并行下载… 0%")
    const downloadPart = async () => {
      while (next < size && !transfer.signal.aborted) {
        const start = next
        next += partSize
        const end = Math.min(next, size) - 1
        const lane = lanes[(start / partSize) % lanes.length]
        const bytes = await readPart(url, lane, grant, unavailable, start, end, size, tag, transfer.signal)
        if (transfer.signal.aborted) return
        await file.write({ type:"write", position:start, data:bytes })
        completed += bytes.byteLength
        setStatus(`正在并行下载… ${Math.floor(completed / size * 100)}%`)
      }
    }
    const workers = Array.from({ length:Math.min(maxConnections, Math.ceil(size / partSize)) }, async () => {
      try { await downloadPart() }
      catch (error) { transfer.abort(); throw error }
    })
    await Promise.allSettled(workers)
    if (transfer.signal.aborted || completed !== size) throw new Error("分段下载中断")
    await file.close()
    if (!ended) setStatus("下载完成。")
  } catch (error) {
    await file?.abort().catch(() => {})
    throw error
  } finally {
    activeTransfer = undefined
  }
}

async function waitArchive(url) {
  const transfer = new AbortController()
  activeTransfer = transfer
  try {
    while (!transfer.signal.aborted) {
      const response = await fetch(url, { method:"HEAD", signal:timedSignal(transfer.signal,30_000) })
      if (response.status !== 202) return response
      await new Promise(resolve => setTimeout(resolve, 1000))
    }
    throw new DOMException("分享已结束", "AbortError")
  } finally {
    activeTransfer = undefined
  }
}

function releaseArchive(url) {
  if (url) void fetch(url, { method:"DELETE", signal:AbortSignal.timeout(15_000) }).catch(() => {})
}

function discardPendingSave() {
  if (pendingSave?.archive) releaseArchive(pendingSave.url)
  pendingSave = undefined
}

async function saveDownload(file) {
  let keepArchive = false
  try {
    await saveParts(file.url, file)
  } catch (error) {
    if (error.name !== "SecurityError") throw error
    keepArchive = true
    nativeDownload(file.url)
  } finally {
    if (file.archive && !keepArchive) releaseArchive(file.url)
  }
}

async function sendDownload(download, prepared) {
  if (busy || ended) return
  busy = true
  updateActions()
  let archiveToRelease
  try {
    if (prepared) {
      await saveDownload(prepared)
      return
    }
    discardPendingSave()
    setStatus("")
    const picker = typeof window.showSaveFilePicker === "function" && typeof AbortSignal.any === "function" &&
      typeof AbortSignal.timeout === "function"
    let url = download.id ? `download?${new URLSearchParams({ id:download.id })}` : "archive"
    if (download.id && !picker) {
      nativeDownload(url)
      return
    }
    let response
    let suggestedName
    if (download.id) {
      const item = catalog.materials.find(candidate => candidate.id === download.id)
      if (item) suggestedName = item.name + item.extension
      response = await fetch(url, { method:"HEAD", signal:AbortSignal.timeout(30_000) })
    } else {
      response = await fetch("archive", { method:"POST", headers,
        body:JSON.stringify({ ids:download.ids, parallel:picker }), signal:AbortSignal.timeout?.(30_000) })
      if (response.ok) {
        const archive = await response.json()
        url = archive.url
        if (response.status !== 202) {
          if (!ended) nativeDownload(url)
          return
        }
        suggestedName = archive.name
        archiveToRelease = url
        if (ended) return
        setStatus("正在准备 ZIP…")
        response = await waitArchive(url)
      }
    }
    if (ended) return
    if (response.status === 503 && !download.id) {
      setStatus("下载任务较多，请稍后重试。")
      return
    }
    if (response.status === 401) {
      catalog.unlocked = false
      busy = false
      requestDownload(download)
      return
    }
    if (!response.ok) throw new Error()
    const size = Number(response.headers.get("Content-Length"))
    const tag = response.headers.get("ETag")
    if (Number.isSafeInteger(size) && size >= parallelThreshold && tag?.startsWith('"') &&
        response.headers.get("Accept-Ranges") === "bytes" && suggestedName) {
      const grant = response.headers.get("X-Share-Relay-Grant")
      const relayHosts = (response.headers.get("X-Share-Relays") ?? "").split(",")
      const relays = grant ? [...new Set(relayHosts)]
        .filter(host => /^[a-z0-9-]+\.trycloudflare\.com$/.test(host) && host !== window.location.hostname)
        .slice(0,9)
        .map(host => {
          const address = new URL(url,window.location.href)
          address.host = host
          return address.href
        }) : []
      const file = { url, size, tag, suggestedName, archive:!download.id, relays, grant }
      archiveToRelease = undefined
      if (navigator.userActivation?.isActive === false) {
        pendingSave = file
        element("status").replaceChildren(button("选择保存位置并下载", () => {
          if (pendingSave !== file || busy || ended) return
          pendingSave = undefined
          setStatus("")
          void sendDownload(download, file)
        }))
      } else {
        await saveDownload(file)
      }
    } else {
      archiveToRelease = undefined
      setStatus("")
      nativeDownload(url)
    }
  } catch (error) {
    if (!ended) setStatus(error.name === "AbortError" ? "已取消保存。" : "下载失败，请重试。")
  } finally {
    releaseArchive(archiveToRelease)
    busy = false
    updateActions()
  }
}

passwordForm.addEventListener("submit", async event => {
  event.preventDefault()
  const submit = passwordForm.querySelector('button[type="submit"]')
  const error = element("passwordError")
  const download = pendingDownload
  submit.disabled = true
  try {
    const response = await fetch("unlock",{ method:"POST",headers,body:JSON.stringify({ password:element("password").value }) })
    if (response.status === 404) { endShare(); return }
    if (!response.ok) {
      error.textContent = response.status === 401 ? "密码错误，请重试。" : "验证失败，请重试。"
      error.hidden = false
      return
    }
    catalog.unlocked = true
    if (dialog.open) { dialog.close(); await sendDownload(download) }
  } catch {
    error.textContent = "连接失败，请重试。"
    error.hidden = false
  } finally { submit.disabled = false }
})

element("cancelPassword").onclick = () => dialog.close()
element("back").onclick = () => { folder = catalog.categories.find(item => item.id === folder)?.parent ?? ""; render() }
element("downloadSelected").onclick = () => requestDownload({ ids:[...selected] })
element("downloadAll").onclick = () => requestDownload({ ids:null })
for (const event of ["contextmenu","dragstart"]) document.addEventListener(event, action => {
  if (action.target.closest(".card-cover,.category-cover")) action.preventDefault()
})
setInterval(tick,1000)
void refresh()
