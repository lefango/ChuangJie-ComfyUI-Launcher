import { Button } from "../../components/ui/button"
import { Switch } from "../../components/ui/switch"
import { sendCommand } from "../../bridge/client"
import type { LauncherState } from "../../bridge/contracts"
import { environmentBlocked } from "../../state/launcher"
import { AttentionControl } from "./AttentionControl"
import { Banner, DraftInput, Field, Section } from "./Fields"

const choices: [string, string, [string, string][]][] = [
  ["device", "生成引擎", [["auto", "由 ComfyUI 自动选择"], ["cuda:0", "CUDA GPU 0"], ["cuda:1", "CUDA GPU 1"], ["cpu", "CPU（较慢）"], ["directml", "DirectML"]]],
  ["vramMode", "显存优化", [["auto", "由 ComfyUI 决定"], ["highvram", "高显存模式"], ["normalvram", "标准显存模式"], ["lowvram", "低显存模式"], ["novram", "无显存模式"]]],
  ["attention", "Cross-Attention 优化方案", [["auto", "自动选择"], ["pytorch", "PyTorch"], ["split", "Split"], ["quad", "Quad"], ["sage", "SageAttention"], ["flash", "FlashAttention"], ["disable-xformers", "禁用 xFormers"]]],
  ["precision", "计算精度", [["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"]]],
  ["previewMethod", "预览图生成模式", [["none", "不生成预览"], ["auto", "自动"], ["latent2rgb", "Latent2RGB"], ["taesd", "TAESD"]]],
  ["vaePrecision", "VAE 计算精度", [["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"], ["bf16", "BF16"]]],
  ["unetPrecision", "扩散模型精度", [["auto", "自动"], ["fp16", "FP16"], ["fp32", "FP32"], ["bf16", "BF16"], ["fp8_e4m3fn", "FP8 E4M3FN"], ["fp8_e5m2", "FP8 E5M2"]]],
]
export function LaunchToggle({ state, name, label, prefix = "advanced" }: { state: LauncherState; name: string; label: string; prefix?: string }) {
  return <label className="option-toggle"><Switch id={`${prefix}-${name}`} data-setting-toggle={name} checked={!!state.launch[name]} disabled={!state.environment} onCheckedChange={value => sendCommand("settings.setValue", { scope: "launch", profileId: state.currentProfileId, name, value })} /><span>{label}</span></label>
}
export function AdvancedPage({ state }: { state: LauncherState }) {
  const set = (name: string, value: string, editId?: string) => sendCommand("settings.setValue", { scope: "launch", profileId: state.currentProfileId, name, value, editId })
  return <div className="standard-page"><Banner title="高级选项" description="调整当前 ComfyUI 的启动参数。" />
    <div className="content-list" key={JSON.stringify([state.currentProfileId, state.environment?.comfyPath])}>
      <Section title="性能设置"><div className="launcher-field-grid">
        {choices.map(([name, label, values]) => <div key={name} className={name === "attention" ? "attention-field" : undefined}><Field label={label}><select className="form-select" data-setting={name} disabled={!state.environment} value={String(state.launch[name] ?? values[0][0])} onChange={event => set(name, event.target.value)}>{values.map(([value, text]) => <option key={value} value={value}>{text}</option>)}</select></Field>{name === "attention" && <AttentionControl state={state} />}</div>)}
      </div><div className="launcher-inline-actions">{[["disableCudaMalloc", "关闭 CUDA 异步内存分配"], ["disableSmartMemory", "关闭智能内存优化"], ["deterministic", "稳定计算"]].map(([name, label]) => <LaunchToggle state={state} name={name} label={label} key={name} />)}</div></Section>
      <Section title="启动设置"><div className="launcher-field-grid">{[["host", "监听地址"], ["port", "服务端口"]].map(([name, label]) => <Field label={label} key={name}><DraftInput label={label} data-setting={name} value={String(state.launch[name] ?? "")} disabled={!state.environment} profileId={state.currentProfileId} onCommit={(value, editId) => set(name, value, editId)} /></Field>)}<LaunchToggle state={state} name="enableCors" label="允许跨域请求" /><LaunchToggle state={state} name="disableCustomNodes" label="禁用全部自定义节点" /></div></Section>
      <Section title="目录与模型路径"><div className="launcher-field-grid">{[["extraModelPaths", "额外模型路径"], ["inputDirectory", "输入目录"], ["outputDirectory", "输出目录"], ["tempDirectory", "临时目录"]].map(([name, label]) => <Field label={label} key={name}><DraftInput label={label} data-setting={name} value={String(state.launch[name] ?? "")} disabled={!state.environment} profileId={state.currentProfileId} onCommit={(value, editId) => set(name, value, editId)} /></Field>)}</div></Section>
      <Section title="额外启动参数"><p>每行是一个独立参数；参数与值分行填写。</p><DraftInput label="额外启动参数" data-setting="extraArguments" multiline value={Array.isArray(state.launch.extraArguments) ? state.launch.extraArguments.join("\n") : ""} disabled={!state.environment} profileId={state.currentProfileId} onCommit={(value, editId) => set("extraArguments", value, editId)} /><div className="launcher-inline-actions"><Button variant="outline" data-command="settings.showLaunchCommand" disabled={!state.environment} onClick={() => sendCommand("settings.showLaunchCommand")}>查看实际启动命令</Button><Button variant="outline" data-command="settings.reset" disabled={environmentBlocked(state)} onClick={() => sendCommand("settings.reset", { profileId: state.currentProfileId })}>恢复默认设置</Button></div></Section>
    </div>
  </div>
}
export function PatchesPage({ state }: { state: LauncherState }) {
  return <div className="standard-page"><Banner title="补丁管理" description="兼容性开关与当前环境同步，保存后下次启动生效。" /><div className="content-list"><Section title="当前环境的兼容性设置"><p>这些选项由启动器按当前环境管理。</p><div className="launcher-inline-actions"><LaunchToggle prefix="patches" state={state} name="disableCustomNodes" label="安全启动：跳过自定义节点" /><LaunchToggle prefix="patches" state={state} name="disableCudaMalloc" label="关闭 CUDA 异步内存分配" /></div><Button variant="outline" data-command="packages.installCore" disabled={environmentBlocked(state)} onClick={() => sendCommand("packages.installCore")}>安装内核依赖</Button></Section></div></div>
}
