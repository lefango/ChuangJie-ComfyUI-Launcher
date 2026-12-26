using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Media;

namespace ChuangJie.Launcher.App;

internal static class U
{
    public static SolidColorBrush Brush(string color)=>new((Color)ColorConverter.ConvertFromString(color));
    public static TextBlock Text(string value,double size=14,bool muted=false)
    {var t=new TextBlock{Text=value,FontSize=size};if(muted)t.SetResourceReference(TextBlock.ForegroundProperty,"Muted");return t;}
    public static Button Button(object title,Action action,bool accent=false,bool flat=false)
    {var b=new Button{Content=title,Margin=new Thickness(0,0,8,0),VerticalAlignment=VerticalAlignment.Center};if(accent)b.SetResourceReference(FrameworkElement.StyleProperty,"AccentButton");if(flat)b.SetResourceReference(FrameworkElement.StyleProperty,"NavButton");b.Click+=(_,_)=>action();return b;}
    public static StackPanel Stack(params UIElement[] items){var s=new StackPanel();foreach(var x in items)s.Children.Add(x);return s;}
    public static WrapPanel Row(params UIElement[] items){var s=new WrapPanel{Orientation=Orientation.Horizontal,VerticalAlignment=VerticalAlignment.Center};foreach(var x in items)s.Children.Add(x);return s;}
    public static ScrollViewer Page(params UIElement[] items)=>new ScrollViewer{Content=new StackPanel(),Padding=new Thickness(18,10,18,20),HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled,VerticalScrollBarVisibility=ScrollBarVisibility.Auto}.With(items);
    private static ScrollViewer With(this ScrollViewer scroll,UIElement[] items){var p=(StackPanel)scroll.Content;foreach(var x in items)p.Children.Add(x);return scroll;}
    public static TextBlock Heading(string text){var t=Text(text,17);t.Margin=new Thickness(0,14,0,12);return t;}
    public static Border Card(string title,string detail,UIElement? action=null,string icon="\uE713")
    {
        var grid=new Grid();grid.ColumnDefinitions.Add(new(){Width=new GridLength(42)});grid.ColumnDefinitions.Add(new(){Width=new GridLength(1,GridUnitType.Star)});grid.ColumnDefinitions.Add(new(){Width=GridLength.Auto});
        var symbol=new TextBlock{Text=icon,FontFamily=new FontFamily("Segoe MDL2 Assets"),FontSize=22,VerticalAlignment=VerticalAlignment.Center};grid.Children.Add(symbol);
        var label=Stack(Text(title,15),Text(detail,12,true));label.Margin=new Thickness(0,0,20,0);label.VerticalAlignment=VerticalAlignment.Center;Grid.SetColumn(label,1);grid.Children.Add(label);
        if(action!=null){if(action is FrameworkElement f){f.VerticalAlignment=VerticalAlignment.Center;f.MaxWidth=460;}Grid.SetColumn(action,2);grid.Children.Add(action);}
        var border=new Border{CornerRadius=new CornerRadius(5),BorderThickness=new Thickness(1),Padding=new Thickness(22,13,22,13),MinHeight=66,Margin=new Thickness(0,0,0,8),Child=grid};border.SetResourceReference(Border.BackgroundProperty,"CardBg");border.SetResourceReference(Border.BorderBrushProperty,"Line");return border;
    }
    public static TextBox Input(string value,Action<string>? changed=null,double width=340,bool multiline=false)
    {var t=new TextBox{Text=value,Width=width,MinHeight=36,AcceptsReturn=multiline,TextWrapping=multiline?TextWrapping.Wrap:TextWrapping.NoWrap,VerticalScrollBarVisibility=multiline?ScrollBarVisibility.Auto:ScrollBarVisibility.Hidden};if(multiline)t.Height=100;if(changed!=null)t.TextChanged+=(_,_)=>changed(t.Text);return t;}
    public static ComboBox Select(IEnumerable<(string Key,string Text)> choices,string value,Action<string> changed,double width=340)
    {var c=new ComboBox{Width=width,SelectedValuePath="Tag"};foreach(var (key,text)in choices)c.Items.Add(new ComboBoxItem{Content=text,Tag=key});c.SelectedValue=value;c.SelectionChanged+=(_,_)=>{if(c.SelectedValue is string key)changed(key);};return c;}
    public static CheckBox Switch(bool value,Action<bool> changed)
    {var c=new CheckBox{IsChecked=value};c.SetResourceReference(FrameworkElement.StyleProperty,"Switch");c.Checked+=(_,_)=>changed(true);c.Unchecked+=(_,_)=>changed(false);return c;}
    public static DataGrid Table(params (string Header,string Property,double Width)[] columns)
    {var table=new DataGrid{Height=340,MinColumnWidth=80,Margin=new Thickness(0,10,0,10)};foreach(var (h,p,w)in columns)table.Columns.Add(new DataGridTextColumn{Header=h,Binding=new Binding(p),Width=w==0?new DataGridLength(1,DataGridLengthUnitType.Star):new DataGridLength(w)});return table;}
}
