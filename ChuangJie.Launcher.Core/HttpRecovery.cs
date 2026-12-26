using System.Net;

namespace ChuangJie.Launcher.Core;

public static class HttpRecovery
{
    // Buffer metadata inside the attempt so a broken body is retried as well as a broken connection.
    public static async Task<HttpResponseMessage> SendAsync(HttpClient http,Func<HttpRequestMessage> requestFactory,CancellationToken ct=default,
        TimeSpan? retryDelay=null,int maxAttempts=5)
    {
        if(maxAttempts<1)throw new ArgumentOutOfRangeException(nameof(maxAttempts));
        Exception? failure=null;
        for(var attempt=1;attempt<=maxAttempts;attempt++)
        {
            ct.ThrowIfCancellationRequested();
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(120));
            using var request=requestFactory();
            try
            {
                var response=await http.SendAsync(request,HttpCompletionOption.ResponseContentRead,timeout.Token);
                if(response.StatusCode!=HttpStatusCode.RequestTimeout&&(int)response.StatusCode<500)return response;
                failure=new HttpRequestException($"服务器暂时不可用（HTTP {(int)response.StatusCode}）。",null,response.StatusCode);
                response.Dispose();
            }
            catch(OperationCanceledException ex)when(!ct.IsCancellationRequested){failure=ex;}
            catch(HttpRequestException ex)when(ex.StatusCode==null){failure=ex;}
            catch(System.Security.Authentication.AuthenticationException ex){failure=ex;}
            catch(IOException ex){failure=ex;}
            if(attempt<maxAttempts)
                await Task.Delay(retryDelay??TimeSpan.FromSeconds(Math.Min(30,attempt*2)),ct);
        }
        throw new HttpRequestException($"网络请求连续失败（已重试 {maxAttempts} 次）：{failure?.Message??"未知网络错误"}",failure);
    }
}

public static class StartupSequence
{
    public static async Task RunAsync(Func<Task<bool>> confirmCurrentVersion,Func<Task> checkDependencies,bool skipDependencyCheck=false)
    {
        if(await confirmCurrentVersion()&&!skipDependencyCheck)await checkDependencies();
    }
}
