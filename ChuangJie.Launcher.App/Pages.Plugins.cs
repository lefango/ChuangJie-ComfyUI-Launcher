using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Data;
using System.Windows.Media;
using System.IO;
using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private bool autoPluginUpdateStarted;
    private bool startupThirdPartyCheckStarted,automaticPluginWork,pluginRefreshRequested;

    private UIElement Plugins()
    {
        var service=new PluginService(runner,settings:settings.Network);
        var table=U.Table(("启用","Enabled",65),("插件名称","DisplayName",220),("GitHub 地址","Remote",0),("更新日期","UpdatedAt",130));
        table.Columns.Clear();table.IsReadOnly=true;table.CanUserAddRows=false;table.MinColumnWidth=70;table.Height=430;
        var progress=U.Text("",12,true);progress.TextWrapping=TextWrapping.Wrap;
        async Task ReloadAsync(CancellationToken ct)
        {table.ItemsSource=await service.ListAsync(Profile,ct);}
        Action refresh=()=>
        {
            if(settings.Profiles.Count==0){table.ItemsSource=Array.Empty<PluginInfo>();progress.Text="请先添加或创建 ComfyUI 环境。";return;}
            Run(ReloadAsync);
        };

        var repository=U.Input("",width:520);
        var hint=U.Text("安装新插件",13,true);hint.Margin=new Thickness(11,0,0,0);hint.IsHitTestVisible=false;
        var inputHost=new Grid{Width=520,Height=36,ToolTip="安装新插件"};inputHost.Children.Add(repository);inputHost.Children.Add(hint);
        repository.TextChanged+=(_,_)=>hint.Visibility=string.IsNullOrEmpty(repository.Text)?Visibility.Visible:Visibility.Collapsed;
        var install=U.Button("安装",()=>
        {
            var address=repository.Text.Trim();
            if(string.IsNullOrWhiteSpace(address)){progress.Text="请输入 Git 仓库地址。";repository.Focus();return;}
            Run(async ct=>
            {
                RequireStopped();progress.Text="正在安装插件…";
                try
                {
                    await service.InstallAsync(Profile,address,settings.Network,message=>
                    {AppendLog(message);Dispatcher.BeginInvoke(()=>progress.Text=message);},ct);
                }
                catch(Exception ex){progress.Text="安装失败："+ex.Message;throw;}
            },()=>{progress.Text="插件安装完成。";repository.Clear();refresh();});
        },accent:true);
        var installBody=U.Stack(U.Text("安装新插件",15),U.Text("输入 Git 仓库地址，安装过程和结果会显示在这里",12,true),U.Row(inputHost,install));
        var installCard=new Border{CornerRadius=new CornerRadius(5),BorderThickness=new Thickness(1),Padding=new Thickness(22,13,22,13),MinHeight=104,Margin=new Thickness(0,0,0,8),Child=installBody};
        installCard.SetResourceReference(Border.BackgroundProperty,"CardBg");installCard.SetResourceReference(Border.BorderBrushProperty,"Line");

        var autoLabel=U.Text("启动时自动安装并更新创界插件",12,true);autoLabel.Margin=new Thickness(0,0,8,0);autoLabel.VerticalAlignment=VerticalAlignment.Center;
        var autoUpdate=new CheckBox{Content="启动时自动更新第三方插件",IsChecked=settings.AutoUpdatePlugins,VerticalAlignment=VerticalAlignment.Center};
        autoUpdate.Click+=(_,_)=>{settings.AutoUpdatePlugins=autoUpdate.IsChecked==true;Save();PostUiSnapshot();};
        var toolbar=U.Row(autoLabel,autoUpdate);
        var listHeader=new Grid{Margin=new Thickness(0,0,0,4)};
        listHeader.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});listHeader.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(1,GridUnitType.Star)});listHeader.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        var listHeading=U.Text("已安装插件",17);listHeading.VerticalAlignment=VerticalAlignment.Center;listHeading.Margin=new Thickness(0,10,0,8);listHeader.Children.Add(listHeading);
        toolbar.HorizontalAlignment=HorizontalAlignment.Right;Grid.SetColumn(toolbar,2);listHeader.Children.Add(toolbar);

        var enabledFactory=new FrameworkElementFactory(typeof(CheckBox));
        enabledFactory.SetValue(FrameworkElement.HorizontalAlignmentProperty,HorizontalAlignment.Center);
        enabledFactory.SetValue(FrameworkElement.VerticalAlignmentProperty,VerticalAlignment.Center);
        enabledFactory.SetBinding(ToggleButton.IsCheckedProperty,new Binding(nameof(PluginInfo.Enabled)){Mode=BindingMode.OneWay});
        enabledFactory.AddHandler(ButtonBase.ClickEvent,new RoutedEventHandler((sender,_)=>
        {
            if(sender is not CheckBox check||check.DataContext is not PluginInfo plugin)return;
            var enabled=check.IsChecked==true;
            if(busy||updateInstalling||closing){check.IsChecked=plugin.Enabled;status.Text="请等待当前任务完成后再修改插件状态。";return;}
            Run(async ct=>
            {
                RequireStopped();
                try{await service.SetEnabledAsync(Profile,plugin.Name,enabled,ct);}
                catch{table.ItemsSource=await service.ListAsync(Profile,CancellationToken.None);throw;}
                await ReloadAsync(ct);
            });
        }));
        table.Columns.Add(new DataGridTemplateColumn{Header="启用",Width=65,CellTemplate=new DataTemplate{VisualTree=enabledFactory}});
        table.Columns.Add(new DataGridTextColumn{Header="插件名称",Binding=new Binding(nameof(PluginInfo.DisplayName)),Width=220});
        table.Columns.Add(new DataGridTextColumn{Header="GitHub 地址",Binding=new Binding(nameof(PluginInfo.DisplayRemote)),Width=new DataGridLength(1,DataGridLengthUnitType.Star),MinWidth=220});
        table.Columns.Add(new DataGridTextColumn{Header="更新日期",Binding=new Binding(nameof(PluginInfo.UpdatedAt)),Width=130});

        var actionFactory=new FrameworkElementFactory(typeof(StackPanel));
        actionFactory.SetValue(StackPanel.OrientationProperty,Orientation.Horizontal);
        actionFactory.SetValue(FrameworkElement.VerticalAlignmentProperty,VerticalAlignment.Center);
        AddRowAction(actionFactory,"最新",plugin=>Run(async ct=>
        {RequireStopped();await service.UpdateAsync(Profile,plugin.Name,AppendLog,ct);await ReloadAsync(ct);},refresh),true);
        AddRowAction(actionFactory,"切换版本",plugin=>ShowVersions(plugin),true);
        AddRowAction(actionFactory,"卸载",plugin=>
        {
            var answer=MessageBox.Show(this,$"确定卸载插件“{plugin.DisplayName}”？此操作会删除它在 custom_nodes 中的目录。","卸载插件",MessageBoxButton.YesNo,MessageBoxImage.Warning);
            if(answer!=MessageBoxResult.Yes)return;
            Run(async ct=>{RequireStopped();await service.UninstallAsync(Profile,plugin.Name,ct);await ReloadAsync(ct);},refresh);
        },false);
        table.Columns.Add(new DataGridTemplateColumn{Header="操作",Width=260,CellTemplate=new DataTemplate{VisualTree=actionFactory}});

        void ShowVersions(PluginInfo plugin)
        {
            if(!plugin.IsGit){progress.Text=$"{plugin.DisplayName} 不是 Git 插件，无法切换版本。";return;}
            Run(async ct=>
            {
                RequireStopped();progress.Text=$"正在获取 {plugin.DisplayName} 的版本…";
                var versions=await service.VersionsAsync(Profile,plugin.Name,true,AppendLog,ct);
                if(versions.Count==0){progress.Text="未找到可切换的版本。";return;}
                var menu=new ContextMenu();
                foreach(var version in versions)
                {
                    var item=new MenuItem{Header=$"{version.Name}  {version.ShortHash}  {version.Date}"+(version.IsCurrent?"  ✓":""),IsEnabled=!version.IsCurrent};
                    item.Click+=(_,_)=>Run(async token=>
                    {RequireStopped();await service.SwitchVersionAsync(Profile,plugin.Name,version.Name,AppendLog,token);await ReloadAsync(token);progress.Text=$"已切换 {plugin.DisplayName} 至 {version.Name}。";},refresh);
                    menu.Items.Add(item);
                }
                menu.IsOpen=true;
                progress.Text=$"已找到 {versions.Count} 个版本。";
            });
        }

        var content=U.Page(U.Heading("插件"),installCard,progress,listHeader,table);
        refresh();
        return content;
    }

    private static void AddRowAction(FrameworkElementFactory panel,string title,Action<PluginInfo> action,bool gitOnly)
    {
        var factory=new FrameworkElementFactory(typeof(Button));factory.SetValue(ContentControl.ContentProperty,title);
        factory.SetValue(FrameworkElement.MarginProperty,new Thickness(0,0,5,0));
        factory.SetValue(FrameworkElement.MinWidthProperty,68d);factory.SetValue(FrameworkElement.HeightProperty,30d);
        if(gitOnly)factory.SetBinding(UIElement.IsEnabledProperty,new Binding(nameof(PluginInfo.IsGit)));
        factory.AddHandler(ButtonBase.ClickEvent,new RoutedEventHandler((sender,_)=>
        {if((sender as Button)?.DataContext is PluginInfo plugin)action(plugin);}));
        panel.AppendChild(factory);
    }

    private void BeginAutomaticPluginUpdates()
    {
        if(testing||!startupVersionReady||settings.Profiles.Count==0||launcher.Status.State!=LaunchState.Stopped)return;
        if(loraOperationGate.CurrentCount==0)return;
        if(autoPluginUpdateStarted)return;
        if(busy)return;
        autoPluginUpdateStarted=true;
        Run(async ct=>
        {
            var profile=Profile;var service=new PluginService(runner,settings:settings.Network);
            var startupProfile=profile.Id==startupProfileId&&!startupThirdPartyCheckStarted;
            var checkThirdParty=startupProfile&&settings.AutoUpdatePlugins;
            if(startupProfile)startupThirdPartyCheckStarted=true;
            automaticPluginWork=true;
            pluginRefreshRequested=pluginRefresh!=null;
            pluginRefresh?.Cancel();pluginRefresh=null;
            var checkedThirdParty=false;
            try
            {
                var required=Path.Combine(profile.ComfyPath,"custom_nodes",PluginService.RequiredPluginName);
                try
                {
                    if(Directory.Exists(required)||Directory.Exists(required+".disabled"))
                    {
                        using var deadline=CancellationTokenSource.CreateLinkedTokenSource(ct);
                        deadline.CancelAfter(TimeSpan.FromSeconds(15));
                        await service.EnsureRequiredPluginAsync(profile,settings.Network,AppendLog,deadline.Token);
                    }
                    else await WithPluginProgressAsync("检查并维护创界插件",log=>
                        service.EnsureRequiredPluginAsync(profile,settings.Network,log,ct));
                }
                catch(Exception ex) when(!ct.IsCancellationRequested)
                {
                    AppendLog("创界插件维护未完成："+ex.Message);
                }
                if(checkThirdParty&&settings.AutoUpdatePlugins)
                {
                    var updates=await service.CheckForUpdatesAsync(profile,settings.Network with{},AppendLog,ct);
                    checkedThirdParty=true;
                    if(updates.Count>0&&settings.AutoUpdatePlugins)
                        await WithPluginProgressAsync("自动更新插件",async log=>{
                            var count=await service.ApplyUpdatesAsync(profile,updates,log,ct);
                            AppendLog($"启动自动更新完成，已更新 {count} 个第三方 Git 插件。");
                        });
                }
                await ReloadPluginsAfterChangeAsync(profile,ct);
            }
            finally
            {
                automaticPluginWork=false;
                var refresh=pluginRefreshRequested&&!checkedThirdParty&&!ct.IsCancellationRequested;
                pluginRefreshRequested=false;
                if(refresh)_=RefreshPluginsAsync();
            }
        },quiet:true);
    }
}
