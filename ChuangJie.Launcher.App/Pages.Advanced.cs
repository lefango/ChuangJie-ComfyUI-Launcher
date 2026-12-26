using System.IO;
using System.Windows;
using System.Windows.Controls;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private UIElement Advanced()
    {
        var p=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);var o=p?.Launch??new LaunchOptions();
        void Changed(){if(p!=null)Save();}
        var heading=new DockPanel();var reset=U.Button("恢复默认设置",()=>{if(p!=null){p.Launch=new();Save();Navigate("advanced");}});reset.Background=U.Brush("#ED443A");DockPanel.SetDock(reset,Dock.Right);heading.Children.Add(reset);heading.Children.Add(U.Heading("性能设置"));
        var controls=new List<UIElement>{heading};
        if(p==null)controls.Add(U.Card("尚未选择环境","请添加环境后保存启动参数",U.Button("添加环境",()=>Navigate("environment"))));
        controls.Add(U.Card("生成引擎","选择参与计算的硬件引擎",U.Select([("auto","由 ComfyUI 自动选择"),("cuda:0","CUDA GPU 0"),("cuda:1","CUDA GPU 1"),("cpu","CPU（较慢）"),("directml","DirectML")],o.Device,x=>{o.Device=x;Changed();}),"\uE7F4"));
        controls.Add(U.Card("显存优化","通过延长计算时间换取更低显存上限要求",U.Select([("auto","由 ComfyUI 决定"),("highvram","高显存模式"),("normalvram","标准显存模式"),("lowvram","低显存模式"),("novram","无显存模式")],o.VramMode,x=>{o.VramMode=x;Changed();}),"\uE950"));
        controls.Add(U.Card("Cross-Attention 优化方案","交叉注意力优化方案，有效降低显存占用量",U.Select([("auto","由 ComfyUI 自动选择"),("pytorch","PyTorch 原生注意力"),("split","Split Cross-Attention"),("quad","Quad Cross-Attention"),("sage","SageAttention"),("flash","FlashAttention"),("disable-xformers","禁用 xFormers")],o.Attention,x=>{o.Attention=x;Changed();}),"\uE8B1"));
        controls.Add(U.Card("计算精度设置","调节计算精度以平衡性能与显存占用",U.Select([("auto","自动"),("fp16","强制 FP16"),("fp32","强制 FP32")],o.Precision,x=>{o.Precision=x;Changed();}),"\uE8EF"));
        controls.Add(U.Card("预览图生成模式","选择生成过程中预览图生成算法",U.Select([("none","不生成预览"),("auto","自动"),("latent2rgb","Latent2RGB"),("taesd","TAESD")],o.PreviewMethod,x=>{o.PreviewMethod=x;Changed();}),"\uEB9F"));
        controls.Add(U.Card("CUDA 异步内存分配","关闭可排查部分 GPU 或依赖组合下的分配器兼容问题",U.Switch(!o.DisableCudaMalloc,x=>{o.DisableCudaMalloc=!x;Changed();}),"\uE950"));
        controls.Add(U.Card("智能内存优化","尽量将模型保留在显存中，减少显存与内存交换",U.Switch(!o.DisableSmartMemory,x=>{o.DisableSmartMemory=!x;Changed();}),"\uE950"));
        controls.Add(U.Card("稳定计算","使用较慢的确定性算法；不同硬件仍可能有结果差异",U.Switch(o.Deterministic,x=>{o.Deterministic=x;Changed();}),"\uEB9F"));
        controls.Add(U.Card("VAE 计算精度","出现黑图时可尝试 FP32；需当前内核支持",U.Select([("auto","自动"),("fp16","FP16"),("fp32","FP32"),("bf16","BF16")],o.VaePrecision,x=>{o.VaePrecision=x;Changed();})));
        controls.Add(U.Card("扩散模型精度","低精度模式需硬件与当前内核支持",U.Select([("auto","自动"),("fp16","FP16"),("fp32","FP32"),("bf16","BF16"),("fp8_e4m3fn","FP8 E4M3FN"),("fp8_e5m2","FP8 E5M2")],o.UnetPrecision,x=>{o.UnetPrecision=x;Changed();})));
        controls.Add(U.Heading("启动设置"));
        controls.Add(U.Card("监听地址","127.0.0.1 仅本机；0.0.0.0 允许局域网访问",U.Input(o.Host,x=>{o.Host=x;Changed();}),"\uE774"));
        controls.Add(U.Card("服务端口","默认 8188；多个环境请使用不同端口",U.Input(o.Port.ToString(),x=>{if(int.TryParse(x,out var n)){o.Port=n;Changed();}}),"\uE968"));
        controls.Add(U.Card("允许跨域请求","开启后向 ComfyUI 传递 --enable-cors-header",U.Switch(o.EnableCors,x=>{o.EnableCors=x;Changed();})));
        controls.Add(U.Card("禁用全部自定义节点","仅用于排查自定义节点引起的启动错误",U.Switch(o.DisableCustomNodes,x=>{o.DisableCustomNodes=x;Changed();})));
        controls.Add(U.Heading("目录与模型路径"));
        foreach(var (name,help,value,set)in new (string,string,string,Action<string>)[]{("额外模型路径","加载 extra_model_paths.yaml；保持原模型位置",o.ExtraModelPaths,x=>o.ExtraModelPaths=x),("输入目录","留空使用 ComfyUI/input",o.InputDirectory,x=>o.InputDirectory=x),("输出目录","留空使用 ComfyUI/output",o.OutputDirectory,x=>o.OutputDirectory=x),("临时目录","留空使用 ComfyUI/temp",o.TempDirectory,x=>o.TempDirectory=x)})
        {var field=U.Input(value,x=>{set(x);Changed();},width:310);controls.Add(U.Card(name,help,U.Row(field,U.Button("…",()=>{var path=name=="额外模型路径"?PickFile("YAML|*.yaml;*.yml"):PickFolder();if(path!=null)field.Text=path;}))));}
        controls.Add(U.Heading("额外启动参数"));controls.Add(U.Text("每行是一个独立参数；参数与值分行填写。保留原始参数名称。",12,true));
        controls.Add(U.Input(string.Join(Environment.NewLine,o.ExtraArguments),x=>{o.ExtraArguments=x.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries).ToList();Changed();},double.NaN,true));
        controls.Add(U.Button("查看实际启动命令",()=>{try{AppendLog(string.Join(" ",LaunchService.BuildArguments(p??new(){Launch=o})));Navigate("console");}catch(Exception ex){ReportError(ex);}}));
        return U.Page(controls.ToArray());
    }
    private UIElement Patches()
    {
        var p=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        return U.Page(U.Heading("补丁管理"),U.Text("ComfyUI 的兼容性设置按当前环境保存，下次启动生效。",14,true),
            U.Card("安全启动","临时跳过全部自定义节点，定位第三方插件导入错误",U.Switch(p?.Launch.DisableCustomNodes??false,x=>{if(p!=null){p.Launch.DisableCustomNodes=x;Save();}})),
            U.Card("禁用 CUDA 异步分配","通过 ComfyUI 官方启动参数切换分配器",U.Switch(p?.Launch.DisableCudaMalloc??false,x=>{if(p!=null){p.Launch.DisableCudaMalloc=x;Save();}})),
            U.Card("修复依赖","安装当前内核自带的 requirements.txt",U.Button("安装内核依赖",()=>Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallRequirementsAsync(Profile,Path.Combine(Profile.ComfyPath,"requirements.txt"),settings.Network,AppendLog,ct);}))));
    }
}

