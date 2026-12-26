using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Threading;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    // Only called by the transparent, non-activating --render-check host.
    // No desktop pointer/keyboard input is generated here.
    private async Task WriteWindowFrameEvidenceAsync(string directory)
    {
        var failures=new List<string>();
        void Check(bool passed,string message){if(!passed)failures.Add(message);}
        var hwnd=new WindowInteropHelper(this).Handle;
        if(!GetWindowRect(hwnd,out var rect))throw new InvalidOperationException("无法读取测试窗口边界。");
        var middleX=(rect.Left+rect.Right)/2;var middleY=(rect.Top+rect.Bottom)/2;
        var points=new[]{
            ("left",rect.Left+1,middleY,10),("right",rect.Right-2,middleY,11),
            ("top",middleX,rect.Top+1,12),("bottom",middleX,rect.Bottom-2,15),
            ("top-left",rect.Left+1,rect.Top+1,13),("top-right",rect.Right-2,rect.Top+1,14),
            ("bottom-left",rect.Left+1,rect.Bottom-2,16),("bottom-right",rect.Right-2,rect.Bottom-2,17)};
        var hits=points.Select(p=>new{edge=p.Item1,expected=p.Item4,actual=(int)SendMessage(hwnd,0x0084,IntPtr.Zero,
            new IntPtr(unchecked((int)(((uint)p.Item3&0xffff)<<16|((uint)p.Item2&0xffff)))))}).ToArray();
        foreach(var hit in hits)Check(hit.actual==hit.expected,"缩放边缘命中错误："+hit.edge);
        var nativeDrag=!nativeWindowFrameFallback&&webView.CoreWebView2.Settings.IsNonClientRegionSupportEnabled;
        var css=await webView.ExecuteScriptAsync("JSON.stringify({drag:getComputedStyle(document.querySelector('#windowDragRegion')).getPropertyValue('app-region'),buttons:getComputedStyle(document.querySelector('.window-controls')).getPropertyValue('app-region')})");
        using var encoded=JsonDocument.Parse(css);
        using var styles=JsonDocument.Parse(encoded.RootElement.GetString()!);
        Check(nativeWindowFrameFallback||nativeDrag,"宿主未启用 WebView2 原生标题栏区域。");
        var htmlTitleHidden=await webView.ExecuteScriptAsync("getComputedStyle(document.querySelector('.titlebar')).display==='none'");
        Check((htmlTitleHidden=="true")==nativeWindowFrameFallback,"系统边框与 HTML 标题栏显示状态不一致。");
        if(nativeWindowFrameFallback)
            Check(WindowStyle==WindowStyle.SingleBorderWindow&&System.Windows.Shell.WindowChrome.GetWindowChrome(this)==null,"旧运行时未启用系统窗口边框。");
        Check(styles.RootElement.GetProperty("drag").GetString()=="drag","HTML 标题栏未声明 app-region:drag。");
        Check(styles.RootElement.GetProperty("buttons").GetString()=="no-drag","窗口按钮未排除拖动区域。");
        var width=Width;var height=Height;
        var sizes=new List<object>();
        try
        {
            foreach(var size in new[]{(MinWidth,MinHeight),(width+120,height+80)})
            {
                Width=size.Item1;Height=size.Item2;
                await Dispatcher.InvokeAsync(()=>UpdateLayout(),DispatcherPriority.ApplicationIdle);
                await Task.Delay(100);
                var raw=await webView.ExecuteScriptAsync("JSON.stringify({width:innerWidth,height:innerHeight,footer:document.querySelector('.statusbar').getBoundingClientRect().bottom,footerHeight:document.querySelector('.statusbar').getBoundingClientRect().height,bodyHeight:document.querySelector('.body').getBoundingClientRect().height,scroll:document.documentElement.scrollHeight})");
                using var json=JsonDocument.Parse(raw);
                using var value=JsonDocument.Parse(json.RootElement.GetString()!);
                var view=value.RootElement.Clone();
                Check(Math.Abs(ActualWidth-size.Item1)<2&&Math.Abs(ActualHeight-size.Item2)<2,"宿主窗口尺寸没有变化。");
                Check(view.GetProperty("footer").GetDouble()<=view.GetProperty("height").GetDouble()+1,"缩放后状态栏超出视口。");
                Check(Math.Abs(view.GetProperty("footerHeight").GetDouble()-28)<1,"状态栏未保持 28px 高度。");
                Check(view.GetProperty("bodyHeight").GetDouble()>view.GetProperty("height").GetDouble()-80,"内容区未填满剩余高度。");
                Check(view.GetProperty("scroll").GetDouble()<=view.GetProperty("height").GetDouble()+1,"缩放后根页面溢出。");
                sizes.Add(new{width=ActualWidth,height=ActualHeight,webViewWidth=webView.ActualWidth,webViewHeight=webView.ActualHeight,viewport=view});
            }
        }
        finally{Width=width;Height=height;await Dispatcher.InvokeAsync(()=>UpdateLayout(),DispatcherPriority.ApplicationIdle);}
        // Use the real trusted WebView2 message bridge, not a mocked dispatcher.
        await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"window.maximize\"]').click()");
        await WaitForWindowStateAsync(WindowState.Maximized);
        Check(webView.Margin==new Thickness(0),"最大化后未移除缩放留边。");
        await webView.ExecuteScriptAsync("document.querySelector('[data-command=\"window.maximize\"]').click()");
        await WaitForWindowStateAsync(WindowState.Normal);
        Check(webView.Margin==new Thickness(nativeWindowFrameFallback?0:6),"还原后缩放留边不正确。");
        var record=new{nativeDrag,nativeWindowFrameFallback,legacyApiFailureSimulated=testing&&SimulateLegacyWindowRegions,styles=styles.RootElement.Clone(),hits,sizes,minWidth=MinWidth,minHeight=MinHeight,
            maximizeRestoreBridge=true,interactiveDesktopDragTested=false,interactiveDesktopResizeTested=false,failures};
        await File.WriteAllTextAsync(Path.Combine(directory,"window-frame-check.json"),JsonSerializer.Serialize(record,new JsonSerializerOptions{WriteIndented=true}));
        if(failures.Count>0)throw new InvalidOperationException(string.Join("\n",failures));
    }

    private async Task WaitForWindowStateAsync(WindowState expected)
    {
        for(var i=0;i<40&&WindowState!=expected;i++)await Task.Delay(50);
        if(WindowState!=expected)throw new InvalidOperationException("WebView2 窗口状态命令未生效："+expected);
        await Dispatcher.InvokeAsync(()=>UpdateLayout(),DispatcherPriority.ApplicationIdle);
    }

    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr window,uint message,IntPtr wParam,IntPtr lParam);
    [DllImport("user32.dll")]
    [return:MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetWindowRect(IntPtr window,out WindowRect rect);
    [StructLayout(LayoutKind.Sequential)]
    private struct WindowRect{public int Left,Top,Right,Bottom;}
}
