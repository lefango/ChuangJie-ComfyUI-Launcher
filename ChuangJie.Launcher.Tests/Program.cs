using System.Reflection;
using ChuangJie.Launcher.Tests;

var cases = Assembly.GetExecutingAssembly().GetTypes()
    .Where(t => t != typeof(Test) && t.GetProperty("Cases", BindingFlags.Static | BindingFlags.Public) != null)
    .SelectMany(t => (IEnumerable<TestCase>)t.GetProperty("Cases")!.GetValue(null)!)
    .Where(t => args.Length == 0 || t.Name.Contains(args[0], StringComparison.OrdinalIgnoreCase)).ToArray();
var failures = 0;
foreach (var test in cases)
{
    try { await test.Run(); Console.WriteLine($"PASS {test.Name}"); }
    catch (Exception ex) { failures++; Console.WriteLine($"FAIL {test.Name}\n{ex}"); }
}
Console.WriteLine($"{cases.Length - failures}/{cases.Length} passed");
return failures == 0 && cases.Length > 0 ? 0 : 1;

namespace ChuangJie.Launcher.Tests
{
    public sealed record TestCase(string Name, Func<Task> Run);
    public static class Test
    {
        public static void True(bool value, string message = "Assertion failed") { if (!value) throw new Exception(message); }
        public static void Equal<T>(T expected, T actual) { if (!EqualityComparer<T>.Default.Equals(expected, actual)) throw new Exception($"Expected {expected}; actual {actual}"); }
        public static async Task ThrowsAsync<T>(Func<Task> action) where T : Exception
        { try { await action(); } catch (T) { return; } throw new Exception($"Expected {typeof(T).Name}"); }
        public static string Fixture(string name)
        {
            var root = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "fixtures", name + "-" + Guid.NewGuid().ToString("N")));
            Directory.CreateDirectory(root); return root;
        }
    }
}
