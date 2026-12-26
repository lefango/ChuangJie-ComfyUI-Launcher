using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private void RequireStopped()
    {if(launcher.Status.State is LaunchState.Running or LaunchState.Starting or LaunchState.Stopping)throw new InvalidOperationException("请先停止 ComfyUI 再修改环境、版本或依赖。");}
    private UIElement EnvironmentPage()
    {
        var stack=U.Stack(U.Heading("环境维护"));
        profilePicker=U.Select(settings.Profiles.Select(x=>(x.Id,x.Name)),settings.ActiveProfileId??"",x=>{if(busy)return;settings.ActiveProfileId=x;Save();Navigate("environment");},400);profilePicker.IsEnabled=!busy;
        stack.Children.Add(U.Card("当前环境","不同环境的配置、版本与依赖分开管理",profilePicker,"\uE8B7"));
        var path=U.Input("",width:390);
        stack.Children.Add(U.Card("添加现有环境","选择绘世整合包、ComfyUI portable 或手动安装目录",U.Row(path,U.Button("浏览",()=>{var v=PickFolder();if(v!=null)path.Text=v;}),U.Button("添加",()=>
        {
            try{RequireStopped();var p=new EnvironmentService(runner).Detect(path.Text);var existing=settings.Profiles.FirstOrDefault(x=>x.ComfyPath.Equals(p.ComfyPath,StringComparison.OrdinalIgnoreCase));if(existing!=null)settings.ActiveProfileId=existing.Id;else{settings.Profiles.Add(p);settings.ActiveProfileId=p.Id;}Save();Navigate("environment");}catch(Exception ex){ReportError(ex);}
        },accent:true)),"\uE710"));
        var current=settings.Profiles.FirstOrDefault(x=>x.Id==settings.ActiveProfileId);
        if(current!=null)
        {
            foreach(var (label,value,update)in new (string,string,Action<string>)[]{("环境名称",current.Name,x=>current.Name=x),("ComfyUI 目录",current.ComfyPath,x=>current.ComfyPath=x),("Python 解释器",current.PythonPath,x=>current.PythonPath=x),("Git 程序",current.GitPath,x=>current.GitPath=x)})
            {var field=U.Input(value,x=>{if(!busy){update(x);Save();}},380);stack.Children.Add(U.Card(label,label=="Python 解释器"?"使用此环境的 Python 运行所有依赖操作":"修改配置不会移动环境文件",U.Row(field,U.Button("…",()=>{var v=label=="ComfyUI 目录"?PickFolder():label=="环境名称"?null:PickFile("程序|*.exe");if(v!=null)field.Text=v;}))));}
            stack.Children.Add(U.Row(U.Button("导入绘世启动设置",()=>{try{var result=PreferenceImporter.Import(current);Save();AppendLog(result);status.Text="已导入支持的启动设置";}catch(Exception ex){ReportError(ex);}}),U.Button("移除环境配置",()=>{try{RequireStopped();settings.Profiles.Remove(current);settings.ActiveProfileId=settings.Profiles.FirstOrDefault()?.Id;Save();Navigate("environment");}catch(Exception ex){ReportError(ex);}})));
        }
        var newName=U.Input("ComfyUI 独立环境",width:350);
        var newPath=U.Input(Path.Combine(dataRoot,"环境","ComfyUI-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")),width:350);
        var seed=U.Input(EnvironmentService.FindOnPath("python.exe")??"",width:350);
        var git=U.Input(EnvironmentService.FindOnPath("git.exe")??"git",width:350);
        var repo=U.Input("https://github.com/Comfy-Org/ComfyUI.git",width:350);
        var create=U.Stack(U.Card("环境名称","在环境列表中显示",newName),U.Card("安装目录","必须为新目录或空目录",U.Row(newPath,U.Button("…",()=>{var v=PickFolder();if(v!=null)newPath.Text=v;}))),U.Card("基础 Python","推荐使用支持当前 PyTorch 的完整 Python，可创建独立 venv",U.Row(seed,U.Button("…",()=>{var v=PickFile("Python|python.exe");if(v!=null)seed.Text=v;}))),U.Card("Git 程序","克隆 ComfyUI 仓库",git),U.Card("ComfyUI 仓库","支持 HTTPS、SSH 或本地仓库",repo),U.Button("创建独立环境",()=>Run(async ct=>{RequireStopped();var p=await new EnvironmentService(runner,settings.Network).CreateAsync(newPath.Text,newName.Text,seed.Text,git.Text,repo.Text,AppendLog,ct);settings.Profiles.Add(p);settings.ActiveProfileId=p.Id;await store.SaveAsync(settings,ct);},()=>Navigate("environment")),accent:true));
        var expander=new Expander{Header="创建全新独立环境",Content=create,Margin=new Thickness(0,20,0,14),Foreground=(System.Windows.Media.Brush)Application.Current.Resources["Fg"]};stack.Children.Add(expander);
        stack.Children.Add(U.Heading("Python 软件包"));
        var packages=U.Table(("包名","Name",0),("当前版本","Version",200));
        var package=U.Input("",width:300);var search=U.Input("",width:220);IReadOnlyList<PythonPackage> installed=[];
        search.TextChanged+=(_,_)=>packages.ItemsSource=installed.Where(x=>x.Name.Contains(search.Text,StringComparison.OrdinalIgnoreCase)).ToArray();
        stack.Children.Add(U.Row(U.Button("刷新列表",()=>Run(async ct=>{installed=await new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).ListAsync(Profile,ct);packages.ItemsSource=installed;})),U.Text("搜索："),search,U.Button("安装 requirements.txt",()=>{var f=PickFile("依赖清单|*.txt");if(f!=null)Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallRequirementsAsync(Profile,f,settings.Network,AppendLog,ct);});})));
        stack.Children.Add(packages);
        stack.Children.Add(U.Row(package,U.Button("安装 / 指定版本",()=>Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallAsync(Profile,[package.Text],settings.Network,AppendLog,ct);})),U.Button("卸载选中包",()=>{if(packages.SelectedItem is PythonPackage p)Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).UninstallAsync(Profile,[p.Name],AppendLog,ct);});})));
        stack.Children.Add(U.Card("安装内核依赖","安装当前 ComfyUI 的 requirements.txt",U.Button("安装",()=>Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallRequirementsAsync(Profile,Path.Combine(Profile.ComfyPath,"requirements.txt"),settings.Network,AppendLog,ct);}))));
        stack.Children.Add(TorchInstaller());return U.Page(stack);
    }
    private UIElement TorchInstaller()
    {
        var source=U.Select([("https://download.pytorch.org/whl/cu128","NVIDIA CUDA 12.8"),("https://download.pytorch.org/whl/cu126","NVIDIA CUDA 12.6"),("https://download.pytorch.org/whl/cpu","CPU")],"https://download.pytorch.org/whl/cu128",_=>{},240);
        var version=U.Input("",width:130);
        return U.Card("PyTorch 版本管理","留空安装所选源的可用版本；指定版本可填写如 2.9.1",U.Row(source,version,U.Button("安装",()=>Run(ct=>{RequireStopped();var network=settings.Network with{PipIndexUrl=(string)source.SelectedValue};return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallAsync(Profile,[string.IsNullOrWhiteSpace(version.Text)?"torch":"torch=="+version.Text,"torchvision","torchaudio"],network,AppendLog,ct);}))),"\uE950");
    }
    private UIElement Versions()
    {
        var remote=U.Text("远程地址：—",16);var branch=U.Text("当前分支：—",16);var version=U.Text("当前版本：—",16);
        var stable=U.Table(("版本 ID","ShortHash",130),("更新内容","Subject",0),("日期","Date",210),("当前","CurrentLabel",80));
        var development=U.Table(("版本 ID","ShortHash",130),("更新内容","Subject",0),("日期","Date",210),("当前","CurrentLabel",80));
        stable.Height=500;development.Height=500;
        var references=new List<GitReference>();
        void SetRows()
        {
            stable.ItemsSource=references.Where(x=>x.Kind=="稳定版").ToArray();
            development.ItemsSource=references.Where(x=>x.Kind=="开发版").GroupBy(x=>x.CommitHash,StringComparer.OrdinalIgnoreCase)
                .Select(g=>g.FirstOrDefault(x=>x.IsCurrent&&!x.IsRemote)??g.FirstOrDefault(x=>x.IsRemote)??g.First()).ToArray();
        }
        async Task LoadAsync(bool fetch,CancellationToken ct)
        {
            var service=new GitService(runner);
            if(fetch)await service.FetchAsync(Profile,AppendLog,ct);
            var current=await service.StatusAsync(Profile,ct);references=(await service.ReferencesAsync(Profile,ct)).ToList();
            var currentRef=references.FirstOrDefault(x=>x.CommitHash.Equals(current.Head,StringComparison.OrdinalIgnoreCase));
            var currentDate=currentRef?.Date??(await service.HistoryAsync(Profile,1,ct)).FirstOrDefault()?.Date??"未知";
            remote.Text="远程地址："+(string.IsNullOrWhiteSpace(current.Remote)?"未配置":current.Remote);
            branch.Text="当前分支："+current.Branch;
            version.Text=$"当前版本：{current.Head}  ({currentDate})  ·  工作区：{(current.IsDirty?"有未提交修改":"干净")}";
            SetRows();
        }
        void Load(bool fetch)
        {
            if(settings.Profiles.All(x=>x.Id!=settings.ActiveProfileId)){remote.Text="远程地址：请先添加 ComfyUI 环境";return;}
            Run(ct=>LoadAsync(fetch,ct));
        }
        void SwitchReference(GitReference selected)=>Run(async ct=>
        {RequireStopped();var service=new GitService(runner);await service.CheckoutAsync(Profile,selected.Name,AppendLog,ct);await LoadAsync(false,ct);});
        DataGridTemplateColumn SwitchColumn()
        {
            var factory=new FrameworkElementFactory(typeof(Button));factory.SetValue(Button.ContentProperty,"切换");
            factory.AddHandler(Button.ClickEvent,new RoutedEventHandler((sender,_)=>{if((sender as Button)?.DataContext is GitReference selected)SwitchReference(selected);}));
            return new DataGridTemplateColumn{Header="操作",Width=90,CellTemplate=new DataTemplate{VisualTree=factory}};
        }
        stable.Columns.Add(SwitchColumn());development.Columns.Add(SwitchColumn());
        Button? stableTab=null;Button? developmentTab=null;
        stableTab=U.Button("稳定版",()=>{stable.Visibility=Visibility.Visible;development.Visibility=Visibility.Collapsed;stableTab!.Background=U.Brush("#414345");stableTab.BorderBrush=U.Brush("#3CA5F6");stableTab.BorderThickness=new Thickness(0,0,0,2);developmentTab!.Background=Brushes.Transparent;developmentTab.BorderThickness=new Thickness(0);},flat:true);
        developmentTab=U.Button("开发版",()=>{stable.Visibility=Visibility.Collapsed;development.Visibility=Visibility.Visible;stableTab!.Background=Brushes.Transparent;stableTab.BorderThickness=new Thickness(0);developmentTab!.Background=U.Brush("#414345");developmentTab.BorderBrush=U.Brush("#3CA5F6");developmentTab.BorderThickness=new Thickness(0,0,0,2);},flat:true);
        foreach(var tab in new[]{stableTab,developmentTab}){tab.Width=160;tab.Height=42;tab.Padding=new Thickness(16,0,16,0);tab.HorizontalContentAlignment=HorizontalAlignment.Left;}
        stableTab.Background=U.Brush("#414345");stableTab.BorderBrush=U.Brush("#3CA5F6");stableTab.BorderThickness=new Thickness(0,0,0,2);development.Visibility=Visibility.Collapsed;
        Button? switchBranch=null;
        switchBranch=U.Button("切换分支",()=>
        {
            var menu=new ContextMenu();
            var options=references.Where(x=>x.Kind=="开发版")
                .GroupBy(x=>x.IsRemote&&x.Name.Contains('/')?x.Name[(x.Name.IndexOf('/')+1)..]:x.Name,StringComparer.Ordinal)
                .Select(g=>g.FirstOrDefault(x=>x.IsRemote)??g.First()).OrderBy(x=>x.Name,StringComparer.OrdinalIgnoreCase).ToArray();
            foreach(var option in options)
            {
                var item=new MenuItem{Header=option.Name,Tag=option.Name};
                item.Click+=(_,_)=>Run(async ct=>{RequireStopped();var service=new GitService(runner);await service.SwitchBranchAsync(Profile,(string)item.Tag,AppendLog,ct);await LoadAsync(false,ct);});
                menu.Items.Add(item);
            }
            if(options.Length==0)menu.Items.Add(new MenuItem{Header="未找到分支",IsEnabled=false});
            switchBranch!.ContextMenu=menu;menu.PlacementTarget=switchBranch;menu.IsOpen=true;
        });
        var tabs=U.Row(stableTab,developmentTab,switchBranch);
        var toolbar=U.Row(U.Button("刷新列表",()=>Load(false)),U.Button("获取远程版本",()=>Load(true)),
            U.Button("更新到最新提交",()=>Run(async ct=>{RequireStopped();var service=new GitService(runner);await service.UpdateAsync(Profile,AppendLog,ct);await LoadAsync(false,ct);}),accent:true));
        var page=U.Page(U.Heading("ComfyUI 内核管理"),remote,branch,version,tabs,toolbar,stable,development,
            U.Card("更新依赖","内核更新后可根据需要重新安装 requirements.txt",U.Button("环境维护",()=>Navigate("environment"))));
        if(!testing)Load(true);
        return page;
    }
    private UIElement LegacyPlugins()
    {
        var table=U.Table(("扩展名称","Name",230),("已启用","Enabled",90),("Git 仓库","IsGit",100),("来源","Remote",0));var repository=U.Input("",width:420);
        Action refresh=()=>Run(async ct=>table.ItemsSource=await new PluginService(runner,settings:settings.Network).ListAsync(Profile,ct));
        return U.Page(U.Heading("自定义节点 / 扩展管理"),U.Row(U.Button("刷新列表",refresh),U.Button("启用",()=>{if(table.SelectedItem is PluginInfo p)Run(ct=>{RequireStopped();return new PluginService(runner,settings:settings.Network).SetEnabledAsync(Profile,p.Name,true,ct);},refresh);}),U.Button("禁用",()=>{if(table.SelectedItem is PluginInfo p)Run(ct=>{RequireStopped();return new PluginService(runner,settings:settings.Network).SetEnabledAsync(Profile,p.Name,false,ct);},refresh);}),U.Button("更新选中扩展",()=>{if(table.SelectedItem is PluginInfo p)Run(ct=>{RequireStopped();return new PluginService(runner,settings:settings.Network).UpdateAsync(Profile,p.Name,AppendLog,ct);});}),U.Button("安装选中扩展依赖",()=>{if(table.SelectedItem is PluginInfo p)Run(ct=>{RequireStopped();return new PackageService(runner,LauncherPaths.InstallationRootFromData(dataRoot)).InstallRequirementsAsync(Profile,Path.Combine(p.Path,"requirements.txt"),settings.Network,AppendLog,ct);});})),table,
            U.Card("从 Git 仓库安装扩展","输入自定义节点仓库的 HTTPS / SSH 地址",U.Row(repository,U.Button("安装",()=>Run(ct=>{RequireStopped();return new PluginService(runner,settings:settings.Network).InstallAsync(Profile,repository.Text,settings.Network,AppendLog,ct);},refresh),accent:true))),U.Card("打开 custom_nodes","禁用操作使用 .disabled 后缀，启用后恢复原目录名",U.Button("打开目录",()=>{try{Open(Path.Combine(Profile.ComfyPath,"custom_nodes"));}catch(Exception ex){ReportError(ex);}})));
    }
    private UIElement PluginInstallPage()
    {
        var repository=U.Input("https://github.com/owner/custom-node",width:520);
        return U.Page(U.Heading("安装新扩展"),U.Card("Git 仓库地址","输入自定义节点仓库的 HTTPS / SSH 地址",U.Row(repository,U.Button("安装",()=>Run(ct=>{RequireStopped();return new PluginService(runner,settings:settings.Network).InstallAsync(Profile,repository.Text,settings.Network,AppendLog,ct);},()=>Navigate("plugins")),accent:true))));
    }
}
