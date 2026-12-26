"""Headless UI regression with an explicit synthetic host, never a personal environment.
Native/real IO verification is recorded separately by the WPF probes.
"""
from pathlib import Path
from playwright.sync_api import sync_playwright
import json
import base64
import os
import sys

sys.stdout.reconfigure(encoding='utf-8')
SOURCE = Path(__file__).resolve().parents[2]
OUT = Path(os.environ.get('LAUNCHER_UI_EVIDENCE', SOURCE.parent / '文档/界面设计/2026-12-07-保留布局重设计/全面迁移验证'))
BASE = os.environ.get('LAUNCHER_UI_BASE', 'http://127.0.0.1:4173/')
COMFY_FIXTURE = 'http://127.0.0.1:8188/'
LEGACY_AI_ROUTES = ['ai-local','ai-local-catalog','ai-local-models','ai-local-vision','ai-local-settings']
ROUTES = ['canvas','home','versions','plugins','python','torch','git','materials','material-output','models','model-clip','model-vae','model-lora','agents','settings','ai','advanced','environment','patches','console']
REPORT = {'kind':'react-application-headless','syntheticHost':True,'nativeWebView2':False,'checks':[],'errors':[],'consoleErrors':[],'externalRequests':[],'performance':{},'geometry':{}}
ENV = {'id':'test-a','name':'隔离测试环境','rootPath':'X:/isolated','comfyPath':'X:/isolated/ComfyUI','pythonPath':'X:/isolated/python.exe','gitPath':'git'}
STATE = {'appVersion':'0.8.6','theme':'gold','status':'未运行','running':False,'launchState':'Stopped','comfyAddress':None,'taskBusy':False,'environment':ENV,'currentProfileId':'test-a','profiles':[ENV],
 'launch':{'device':'auto','vramMode':'auto','attention':'auto','precision':'auto','previewMethod':'none','vaePrecision':'auto','unetPrecision':'auto','host':'127.0.0.1','port':8188,'extraArguments':[]},
 'settings':{'autoOpenBrowser':True,'autoUpdatePlugins':True,'browserPath':'','launchDestination':'canvas','network':{'proxyAddress':'','pipIndexUrl':'https://pypi.org/simple'}},'logs':[],
 'versions':[{'name':'v0.46.0','commitHash':'a'*40,'subject':'当前稳定版','date':'2026-12-01T18:07:00Z','publishedAt':'2026-12-01T20:07:00Z','kind':'稳定版','isCurrent':True},{'name':'v0.45.0','commitHash':'b'*40,'subject':'前一稳定版','date':'2026-11-20T18:08:00Z','kind':'稳定版','isCurrent':False}],
 'plugins':[{'name':'ComfyUI-ChuangJie','enabled':True,'isGit':True,'remote':'https://github.com/lefango/ComfyUI-ChuangJie.git','updatedAt':'2026-12-07 15:42'},{'name':'FixturePlugin','enabled':True,'isGit':True,'remote':'https://github.com/example/Fixture.git','updatedAt':'2026-12-06 09:17'}],
 'packages':[{'name':'fixture-package','version':'1.0'}], 'componentPages':{}, 'attention':{'profileId':'test-a','pythonPath':ENV['pythonPath'],'available':True,'loading':False,'message':'隔离测试检测成功'},'canRollbackComponents':True}
INIT = r"""state => {
 window.__sent=[];window.__listeners=new Set();window.__fixture=state;window.__heldMaterials=[];
 window.__emit=m=>{for(const listener of window.__listeners)listener({data:m})};
  const identity={comfyPath:state.environment?.comfyPath||'X:/isolated/ComfyUI',userDirectory:'X:/isolated/user',userId:'default',libraryPath:'X:/isolated/library',roots:['X:/isolated/loras'],capabilities:{crossProcessLock:true}};
 const models={
  model:{root:'diffusion_models',file:'fixture-main.safetensors',categories:[]},
  clip:{root:'text_encoders',file:'fixture-clip.safetensors',categories:[]},
  vae:{root:'vae',file:'fixture-vae.safetensors',categories:[]},
 };
 const telaAssets=[
  {id:'fixture-image',name:'Tela 参考图',kind:'image',meta:'素材库 · 1024×576',source:'library',cover:null},
  {id:'fixture-video',name:'Tela 参考视频',kind:'video',meta:'素材库 · 00:04',source:'library',cover:null},
  {id:'fixture-audio',name:'Tela 参考音频',kind:'audio',meta:'素材库 · 00:08',source:'library',cover:null}
 ];
 window.chrome={webview:{addEventListener:(type,fn)=>window.__listeners.add(fn),removeEventListener:(type,fn)=>window.__listeners.delete(fn),postMessage:m=>{
  window.__sent.push(m); const p=m.payload||{};
  if(m.command==='device.status'){
   const memory={usedMiB:8192,totalMiB:16384};
   const gpu=window.__noGpu?null:{name:'测试显卡',utilization:0,usedMiB:2048,totalMiB:8192,temperature:48.4};
   setTimeout(()=>__emit({type:'deviceStatus',status:{memory,gpu}}),0);
  }
  if(m.command==='shares.request'){
   const defaults=window.__shareDefaults;
   if(p.action==='create'){
    window.__shareDraft={...p.body,token:'fixture-share',expiresAt:'2099-12-31T00:00:00Z',hasPassword:true,cancelled:false,url:'https://fixture.trycloudflare.com/s/fixture-share/'};
   }
   setTimeout(()=>__emit({type:'shares.result',requestId:p.requestId,ok:true,defaults,shares:window.__shareDraft?[window.__shareDraft]:[]}),0);
  }
  if(m.command==='materials.request'){
   const complete=()=>{
    let library=JSON.parse(localStorage.getItem('__synthetic_materials')||'{"version":1,"revision":0,"categories":[],"materials":[]}');
    if(window.__failMaterialNext&&p.operation!=='library'){window.__failMaterialNext=false;__emit({type:'materials.result',requestId:p.requestId,ok:false,error:'隔离测试文件占用'});return}
    if(p.operation!=='library'&&p.revision!==undefined&&p.revision!==library.revision){__emit({type:'materials.result',requestId:p.requestId,ok:false,error:'隔离测试版本冲突'});return}
    if(p.operation==='category.save')library.categories=[...library.categories.filter(x=>x.id!==p.body.id),p.body];
    if(p.operation==='material.save')library.materials=[...library.materials.filter(x=>x.id!==p.body.id),{...p.body,updatedAt:new Date().toISOString()}];
    if(p.operation==='category.delete'){const scope=new Set([p.body.id]);let changed=true;while(changed){changed=false;for(const item of library.categories)if(scope.has(item.parent)&&!scope.has(item.id)){scope.add(item.id);changed=true}}library.categories=library.categories.filter(x=>!scope.has(x.id));library.materials=library.materials.filter(x=>!scope.has(x.categoryId))}
    if(p.operation==='material.delete')library.materials=library.materials.filter(x=>x.id!==p.body.id);
    if(p.operation!=='library')library.revision++;
    localStorage.setItem('__synthetic_materials',JSON.stringify(library));
    __emit({type:'materials.result',requestId:p.requestId,ok:true,library,rootPath:'X:/isolated/素材库'});
   };
   if(window.__holdMaterials&&p.operation!=='library')window.__heldMaterials.push(complete);else setTimeout(complete,0);
  }
  if(m.command==='tela.assets'){
   setTimeout(()=>__emit({type:'tela.assets.result',assets:telaAssets}),0)
  }
  if(m.command==='tela.favoriteOutput')setTimeout(()=>{
   if(window.__failTelaFavorite){window.__failTelaFavorite=false;__emit({type:'tela.assets.result',favoriteName:p.name});return}
   if(!telaAssets.some(item=>item.favoriteOf===p.name))telaAssets.push({id:'media:fixture-favorite/'+p.name,name:p.name,kind:'video',meta:'已收藏 · MP4',favoriteOf:p.name})
   __emit({type:'tela.assets.result',assets:telaAssets,favoriteName:p.name})
  },60)
  if(m.command==='tela.status')setTimeout(()=>__emit({type:'tela.status',installed:true,healthy:true,ready:true,version:'0.5.26',variant:'cu134',message:'Tela 已就绪'}),0)
  if(m.command==='tela.models')setTimeout(()=>__emit({type:'tela.models.result',ok:true,models:[{id:'fixture-tela-model',name:'Fixture Tela 模型',isUpscaler:false},{id:'fixture-latent',name:'Fixture Latent Upscaler',isUpscaler:true}]}),0)
  if(m.command==='tela.render'){
   window.__telaRender=p
   setTimeout(()=>__emit({type:'tela.job',id:'fixture-tela-job',status:'queued',progress:12,message:'已加入 Tela 队列'}),0)
   setTimeout(()=>__emit({type:'tela.job',id:'fixture-tela-job',status:'in_progress',progress:55,message:'正在生成 Tela 预览'}),20)
   setTimeout(()=>__emit({type:'tela.preview',jobId:'fixture-tela-job',url:'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII='}),30)
   if(p.prompt==='cancel fixture')return
   setTimeout(()=>{__emit({type:'tela.output',jobId:'fixture-tela-job',name:'fixture-tela.mp4',url:'https://outputs.launcher.local/output_media/fixture-tela.mp4?version=1'});__emit({type:'tela.job',id:'fixture-tela-job',status:'completed',progress:100,message:'视频已生成'})},50)
  }
  if(m.command==='tela.cancel')setTimeout(()=>__emit({type:'tela.job',id:'fixture-tela-job',status:'cancelled',progress:0,message:'任务已取消'}),0)
  if(m.command==='tela.checkUpdates')setTimeout(()=>__emit({type:'tela.update',message:'发现 v0.5.27',assets:[{version:'0.5.27',variant:'cu134',size:123}]}),0)
  if(m.command==='tela.installVersion')setTimeout(()=>__emit({type:'tela.update',message:'已切换到 v0.5.27'}),0)
  if(m.command==='tela.importAsset')setTimeout(()=>__emit({type:'tela.assets.result',ok:true,assets:[],importedIds:[]}),0)
  if(m.command==='output.request'){
   const pixel='data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=';
   setTimeout(()=>__emit({type:'output.result',requestId:p.requestId,ok:true,rootPath:'X:/isolated/materials/output_images',images:[
    {id:'output-mist',name:'valley_morning_00001.png',relativePath:'landscape/valley_morning_00001.png',updatedAt:'2026-12-21T10:00:00Z',size:2840312,url:pixel},
    {id:'output-sunset',name:'coastline_sunset_00003.png',relativePath:'landscape/coastline_sunset_00003.png',updatedAt:'2026-12-21T09:00:00Z',size:3102784,url:pixel},
    {id:'output-neon',name:'neon_street_00007.png',relativePath:'style-tests/neon_street_00007.png',updatedAt:'2026-12-21T08:00:00Z',size:4331520,url:pixel},
    {id:'output-nebula',name:'nebula_study_00002.png',relativePath:'style-tests/nebula_study_00002.png',updatedAt:'2026-12-21T07:00:00Z',size:2512906,url:pixel}
   ]}),0);
  }
  if(m.command==='settings.setTheme'){state.theme=p.theme;setTimeout(()=>__emit({type:'snapshot',state}),0)}
  if(m.command==='settings.setValue'&&!window.__holdSettings){const target=p.scope==='launch'?state.launch:['proxyAddress','pipIndexUrl'].includes(p.name)?state.settings.network:state.settings;target[p.name]=p.name==='port'?Number(p.value):p.name==='extraArguments'?p.value.split(/\r?\n/).map(x=>x.trim()).filter(Boolean):p.name==='pipIndexUrl'?(p.value.trim()||'https://pypi.org/simple'):p.value;setTimeout(()=>{__emit({type:'snapshot',state});if(p.editId)__emit({type:'settingSaved',editId:p.editId,value:Array.isArray(target[p.name])?target[p.name].join('\n'):String(target[p.name])})},0)}
  if(m.command==='settings.reset'){state.launch={...state.launch,port:8188,extraArguments:[]};setTimeout(()=>{__emit({type:'snapshot',state});__emit({type:'launchSettingsReset',profileId:state.currentProfileId})},0)}
  if(m.command==='ai.configs.get'||m.command==='ai.configs.save'){
   if(m.command==='ai.configs.save'){
    window.__aiConfigs=(p.configs||[]).map(c=>({...c,apiKeySet:!!c.apiKey||!!window.__aiConfigs?.find(saved=>saved.id===c.id)?.apiKeySet,apiKey:undefined}));
    window.__aiDefaultId=p.defaultId;
   }
   setTimeout(()=>__emit({type:'aiConfigs',requestId:p.requestId,ok:true,configs:window.__aiConfigs||[],defaultId:window.__aiDefaultId??null}),0);
  }
  if(m.command==='ai.config.test')setTimeout(()=>__emit({type:'aiTestResult',requestId:p.requestId,ok:true,message:'测试成功',elapsedMs:12}),0);
  if(m.command==='ai.models.list')setTimeout(()=>__emit({type:'aiModels',requestId:p.requestId,ok:true,models:['fixture-chat','fixture-reasoner'],error:'',elapsedMs:12}),0);
  if(m.command==='ai.chat')setTimeout(()=>__emit({type:'aiChatResult',requestId:p.requestId,ok:true,content:'隔离测试回复',completionTokens:6,tokensEstimated:false,elapsedMs:20,error:''}),0);
  if(m.command==='lora.request' && models[p.scope]){
   const model=models[p.scope], scopedIdentity={...identity,scope:p.scope,libraryPath:`X:/isolated/models/${p.scope}`,roots:[`X:/isolated/${model.root}`]};
   let result=scopedIdentity;
   if(p.operation==='library'){
    const item=model.item??{id:model.file,file:model.file,name:model.file.replace('.safetensors',''),notes:'',categories:[],revision:0};
    const items=(!p.query?.q||[item.file,item.name,item.notes].some(value=>value?.includes(p.query.q)))&&(!p.query?.category||p.query.category==='uncategorized'&&!item.categories.length||item.categories.includes(p.query.category))?[item]:[];
    result={items,categories:model.categories,total:items.length,offset:0,limit:p.query?.limit??48};
   }
   if(p.operation==='category'){
    result={...p.body,revision:p.body.revision+1};
    model.categories=[...model.categories.filter(category=>category.id!==result.id),result];
   }
   if(p.operation==='model'){
    const category=model.categories.find(category=>category.id===p.body.categories[0]);
    const file=`${category?.name??'未分类'}/${p.body.name}/${model.file}`;
    model.item={...p.body,id:file,file,revision:p.body.revision+1};
    result={...model.item,old_file:p.body.file,moves:[{old_file:p.body.file,file}]};
   }
   setTimeout(()=>__emit({type:'model.result',requestId:p.requestId,environmentId:p.environmentId,scope:p.scope,ok:true,mode:'offline',identity:scopedIdentity,result}),0);
  }
  else if(m.command==='lora.request'){
   const complete=()=>{
    if(p.operation==='lora'&&window.__failLoraNext){window.__failLoraNext=false;__emit({type:'lora.result',requestId:p.requestId,environmentId:p.environmentId,ok:false,mode:'conflict',identity,error:'隔离测试版本变化'});return}
    if(p.operation==='lora')window.__largeLora=(window.__largeLora||[]).map(item=>item.file===p.body.file?{...item,...p.body,revision:item.revision+1}:item);
    if(p.operation==='category')window.__loraCategories=[...(window.__loraCategories||[]).filter(item=>item.id!==p.body.id),{...p.body,revision:p.body.revision+1}];
    if(p.operation==='delete-lora-file')window.__largeLora=(window.__largeLora||[]).filter(item=>item.file!==p.body.file);
    const all=(window.__largeLora||[]).filter(x=>!p.query?.q||x.name.includes(p.query.q)),offset=p.query?.offset||0,limit=p.query?.limit||24;
    const result=p.operation==='describe'?identity:p.operation==='lora'?window.__largeLora.find(item=>item.file===p.body.file):p.operation==='category'?window.__loraCategories.find(item=>item.id===p.body.id):{items:all.slice(offset,offset+limit),categories:window.__loraCategories||[],total:all.length,offset,limit};
    __emit({type:'lora.result',requestId:p.requestId,environmentId:p.environmentId,ok:true,mode:'offline',identity,result});
   };
   if(window.__holdLoraRead&&p.operation==='library'&&p.query?.limit===200)(window.__heldLoraReads??=[]).push(complete);
   else if(window.__holdLora&&['lora','category','delete-empty-category','delete-lora-file'].includes(p.operation))(window.__heldLora??=[]).push(complete);else setTimeout(complete,0);
  }
 }}};
 addEventListener('DOMContentLoaded',()=>setTimeout(()=>__emit({type:'snapshot',state}),100));
} """

def check(name, passed, detail=None):
    REPORT['checks'].append({'name':name,'passed':bool(passed),'detail':detail})
    if not passed: raise AssertionError(f'{name}: {detail}')

def navigate(page, route):
    page.evaluate('(route)=>launcherUi.navigate(route)',route)
    page.wait_for_selector(f'#page-{route}.active')
    page.wait_for_timeout(280)

def drag_materials(page, names, event='drop', oversized=False):
    page.locator('#page-materials .materials-page').evaluate('''(node, options)=>{
      const dt=new DataTransfer();
      const canvas=document.createElement('canvas');canvas.width=80;canvas.height=64;
      canvas.getContext('2d').fillRect(0,0,80,64);
      const bytes=Uint8Array.from(atob(canvas.toDataURL('image/png').split(',')[1]),char=>char.charCodeAt(0));
      for(const name of options.names)dt.items.add(new File([options.oversized?new Uint8Array(64*1024*1024+1):bytes],name,{type:name.endsWith('.txt')?'text/plain':'image/png'}));
      node.dispatchEvent(new DragEvent(options.event,{bubbles:true,cancelable:true,dataTransfer:dt}));
    }''', {'names':names,'event':event,'oversized':oversized})

def verify_first_install_ui(browser):
    context=browser.new_context(viewport={'width':1040,'height':720},reduced_motion='reduce')
    empty_state=json.loads(json.dumps(STATE))
    empty_state.update({'environment':None,'currentProfileId':'','profiles':[],'versions':[]})
    context.add_init_script(f'({INIT})({json.dumps(empty_state,ensure_ascii=False)})')
    page=context.new_page()
    try:
        page.goto(BASE+'#/versions')
        page.wait_for_selector('#page-versions.active [data-command="kernel.installFirst"]')
        button=page.locator('#page-versions [data-command="kernel.installFirst"]')
        check('new users can find the first ComfyUI environment installation',button.is_enabled() and '安装并初始化 ComfyUI' in button.inner_text())
        check('first environment setup explains the required disk space','15 GB' in page.locator('#page-versions').inner_text())
        check('opening the empty kernel page never starts an installation automatically',not page.evaluate('__sent.some(({command})=>command==="kernel.installFirst")'))
        button.click()
        page.wait_for_function('__sent.some(({command})=>command==="kernel.installFirst")')
        check('first environment setup reaches the host only after the user starts it',page.evaluate('__sent.filter(({command})=>command==="kernel.installFirst").length===1'))
    finally:
        context.close()

def verify_online_ai(browser):
    context=browser.new_context(viewport={'width':1040,'height':720},reduced_motion='reduce')
    context.add_init_script(f'({INIT})({json.dumps(STATE,ensure_ascii=False)})')
    context.add_init_script('''(() => {
      window.__aiConfigs = [
        {id:"other",name:"备用模型",model:"fixture-other",apiBase:"https://fixture.invalid/v1",enabled:true},
        {id:"online",name:"在线测试模型",model:"fixture-default",apiBase:"https://fixture.invalid/v1",apiKeySet:true,enabled:true},
        {id:"disabled",name:"停用模型",model:"fixture-disabled",apiBase:"https://fixture.invalid/v1",enabled:false}
      ];
      window.__aiDefaultId = "online";
      const key = "chuangjie.agents.workspace.v1";
      if (localStorage.getItem(key) === null) {
        const messages = [
          {id:"prompt",role:"user",content:"旧问题",createdAt:1000},
          {id:"reply",role:"assistant",content:"旧回复",createdAt:2000},
          {id:"error",role:"error",content:"旧错误",createdAt:3000}
        ];
        localStorage.setItem(key, JSON.stringify({
          activeId:"old-chat",
          conversations:[{id:"old-chat",title:"旧会话",createdAt:1000,updatedAt:3000,messages}]
        }));
      }
    })()''')
    page=context.new_page()
    try:
        page.goto(BASE+'#/'+LEGACY_AI_ROUTES[0])
        page.wait_for_selector('#page-ai.active #aiAddConfig',timeout=5000)
        check('old AI bookmark opens online settings',page.evaluate('location.hash')=='#/ai')
        for alias in LEGACY_AI_ROUTES:
            navigate(page,'home')
            page.evaluate('(route)=>__emit({type:"navigate",page:route})',alias)
            page.wait_for_selector('#page-ai.active',timeout=5000)
            check(alias+' redirects to online settings',page.evaluate('location.hash')=='#/ai' and page.locator(f'#page-{alias}').count()==0)
        navigate(page,'home')
        page.evaluate('(route)=>{location.hash = "/"+route}',LEGACY_AI_ROUTES[-1])
        page.wait_for_selector('#page-ai.active',timeout=5000)
        check('old AI hash changes redirect to online settings',page.evaluate('location.hash')=='#/ai')
        page.locator('#page-ai').get_by_text('在线测试模型',exact=True).click()
        check('online settings show the saved key as a placeholder',page.locator('#aiConfigKey').input_value()=='' and '已保存' in page.locator('#aiConfigKey').get_attribute('placeholder'))
        page.locator('#aiFetchModels').click()
        page.wait_for_selector('#aiModelsStatus')
        check('AI models are fetched from the configured provider before selection',
              page.locator('#aiConfigModel').is_disabled() is False and
              page.locator('#aiConfigModel option').all_text_contents()[-2:]==['fixture-chat','fixture-reasoner'] and
              page.evaluate('__sent.some(({command,payload})=>command==="ai.models.list" && payload.config.apiBase==="https://fixture.invalid/v1" && !("apiKey" in payload.config))'))
        page.locator('#aiConfigModel').select_option('fixture-reasoner')
        check('selected provider model replaces the saved selection',page.locator('#aiConfigModel').input_value()=='fixture-reasoner')
        system_prompt=page.get_by_label('提示词注入')
        check('system prompt starts empty',system_prompt.input_value()=='')
        system_prompt.fill('请用中文回答。')
        page.locator('#aiConfigTest').click()
        page.wait_for_selector('#aiTestStatus')
        check('online configuration testing reaches the host', '测试成功' in page.locator('#aiTestStatus').inner_text())
        check('online test sends the configured system prompt',page.evaluate('__sent.some(({command,payload})=>command==="ai.config.test" && payload.config.systemPrompt==="请用中文回答。")'))
        page.locator('#aiConfigName').fill('更新后的在线模型')
        page.get_by_text('已自动保存',exact=True).wait_for()
        check('online configuration autosaves through the existing host command',
              page.evaluate('__sent.some(({command,payload})=>command==="ai.configs.save" && payload.configs.some(config=>config.id==="online" && config.name==="更新后的在线模型" && config.systemPrompt==="请用中文回答。" && !("apiKey" in config) && !("description" in config)))'))
        navigate(page,'agents')
        composer=page.locator('#page-agents .agents-composer-tools')
        check('agents open both reusable prompt templates and material selection',composer.get_by_role('button',name='模板',exact=True).is_enabled() and composer.get_by_role('button',name='素材',exact=True).is_enabled())
        check('agents sidebar tools are removed',page.locator('#page-agents .agents-tools-panel').count()==0)
        model=page.locator('#agentModelCard')
        check('agents remove the top model selector',page.locator('#agentModel').count()==0 and page.locator('#page-agents .agents-topbar-actions').count()==0)
        model.get_by_text('fixture-reasoner',exact=True).wait_for()
        check('agents show the selected online model on the sidebar card','fixture-reasoner' in model.inner_text())
        selection=page.locator('#agentInput').evaluate('element=>({background:getComputedStyle(element,"::selection").backgroundColor,color:getComputedStyle(element,"::selection").color})')
        check('agent text selection uses high-contrast theme colors',selection=={'background':'rgb(235, 199, 129)','color':'rgb(33, 23, 4)'})
        composer.get_by_role('button',name='模板',exact=True).click()
        template_dialog=page.get_by_role('dialog',name='提示词模板')
        template_dialog.wait_for()
        check('new agent installs start with an empty user-managed template library',
              template_dialog.get_by_text('还没有提示词模板',exact=True).is_visible() and template_dialog.get_by_role('button',name='暮色海岸').count()==0)
        template_dialog.locator('.template-tools').get_by_role('button',name='新建模板',exact=True).click()
        template_name='海岸晚霞创作'
        template_content='写一组海岸晚霞绘画提示词，优先说明光线、构图和海面细节。'
        template_dialog.get_by_label('模板名称').fill(template_name)
        template_dialog.get_by_label('模板分类').fill('场景')
        template_dialog.get_by_label('模板内容').fill(template_content)
        template_dialog.get_by_role('button',name='保存模板',exact=True).click()
        page.wait_for_function('document.querySelector("#applyAgentTemplate")?.disabled===false')
        check('agent templates are fully configurable and saved locally',
              page.evaluate('(content)=>JSON.parse(localStorage.getItem("chuangjie.agents.prompt-templates.v1")).some(item=>item.name==="海岸晚霞创作" && item.category==="场景" && item.content===content)',template_content))
        template_dialog.get_by_role('button',name='使用模板',exact=True).click()
        template_dialog.wait_for(state='detached')
        check('selected template appears by preset name without filling the visible draft',
              page.locator('.agents-template-chip strong').inner_text()==template_name and page.locator('#agentInput').input_value()=='' and template_content not in page.locator('#agentInput').input_value())
        composer.get_by_role('button',name='模板',exact=True).click()
        template_dialog.wait_for()
        check('saved agent templates remain available after reopening the dialog',template_dialog.get_by_role('button',name='编辑模板：'+template_name).count()==1)
        updated_template_name='已编辑的海岸模板'
        template_dialog.get_by_label('模板名称').fill(updated_template_name)
        template_dialog.get_by_role('button',name='保存模板',exact=True).click()
        page.wait_for_function('(name)=>JSON.parse(localStorage.getItem("chuangjie.agents.prompt-templates.v1")).some(item=>item.name===name)',arg=updated_template_name)
        check('agent templates can be edited and resaved',template_dialog.get_by_role('button',name='编辑模板：'+updated_template_name).count()==1)
        template_dialog.get_by_role('button',name='使用模板',exact=True).click()
        template_dialog.wait_for(state='detached')
        page.locator('#agentInput').fill('我想创作一幅海岸晚霞。')
        cover=page.evaluate('''()=>{const canvas=document.createElement('canvas');canvas.width=24;canvas.height=18;const context=canvas.getContext('2d');context.fillStyle='#d7a94b';context.fillRect(0,0,24,18);return canvas.toDataURL('image/png')}''')
        fixture_library={'version':1,'revision':1,'categories':[{'id':'agent-category','name':'智能体测试分类','parent':'','cover':None}],
            'materials':[{'id':'agent-image','name':'智能体测试图片','categoryId':'agent-category','note':'侧光与暖色','cover':cover,'updatedAt':'2026-12-21T09:00:00Z'}]}
        page.evaluate('(library)=>localStorage.setItem("__synthetic_materials",JSON.stringify(library))',fixture_library)
        composer.get_by_role('button',name='素材',exact=True).click()
        picker=page.get_by_role('dialog',name='选择素材')
        picker.wait_for()
        picker.get_by_role('button',name='进入分类：智能体测试分类').click()
        image_button=picker.get_by_role('button',name='选择素材：智能体测试图片')
        image_button.wait_for()
        check('agent material picker renders locally stored image covers',image_button.locator('img').evaluate('image=>image.complete&&image.naturalWidth===24'))
        image_button.click()
        picker.locator('[aria-pressed="false"]').filter(has_text='已选图片').click()
        check('agent picker retains selection across catalog views','已选 1 个' in picker.inner_text())
        picker.locator('#materialPickerConfirm').click()
        picker.wait_for(state='detached')
        check('agent image is attached while keeping the text draft','智能体测试图片' in page.locator('.agents-attachment-list').inner_text() and '我想创作一幅海岸晚霞。' in page.locator('#agentInput').input_value())
        check('selected template name remains beside attached images','已编辑的海岸模板' in page.locator('.agents-template-chip').inner_text())
        check('agents restore the stored conversation',page.locator('#page-agents h1').inner_text()=='旧会话' and page.get_by_text('旧回复',exact=True).is_visible() and page.get_by_text('旧错误',exact=True).is_visible())
        model.click()
        menu=page.locator('#agentModelMenu')
        menu.wait_for()
        check('agents open the model list above the sidebar card',menu.locator('[data-model-id]').count()==2 and menu.bounding_box()['y']+menu.bounding_box()['height']<=model.bounding_box()['y']+1)
        menu.locator('[data-model-id="other"]').click()
        menu.wait_for(state='detached')
        check('agents switch models inside the model list','备用模型' in model.inner_text())
        page.locator('#agentInput').fill('继续旧会话')
        page.locator('#agentSend').click()
        page.get_by_text('隔离测试回复',exact=True).wait_for()
        payload=page.evaluate('__sent.find(message=>message.command==="ai.chat").payload')
        check('agents continue stored turns through the selected online model',payload['configId']=='other' and payload['messages']==[
            {'role':'user','content':'旧问题'}, {'role':'assistant','content':'旧回复'}, {'role':'user','content':'继续旧会话'}
        ])
        check('selected prompt template is sent separately from the visible conversation',
              payload.get('templatePrompt')=='写一组海岸晚霞绘画提示词，优先说明光线、构图和海面细节。' and
              all(payload['templatePrompt'] not in message['content'] for message in payload['messages']))
        check('agents display online reply token statistics','Tokens 6' in page.locator('[data-agent-stat=tokens]').inner_text())
        check('agents expose no local model controls or commands',page.locator('#agentLocalModel').count()==0 and
              page.evaluate('!__sent.some(({command})=>command.startsWith("localAi.") || command==="ai.chat.local")'))
        page.reload()
        page.get_by_text('隔离测试回复',exact=True).wait_for()
        check('user-created and edited prompt templates survive a page reload',page.evaluate('JSON.parse(localStorage.getItem("chuangjie.agents.prompt-templates.v1")).some(item=>item.name==="已编辑的海岸模板")'))
        composer=page.locator('#page-agents .agents-composer-tools')
        composer.get_by_role('button',name='模板',exact=True).click()
        template_dialog=page.get_by_role('dialog',name='提示词模板')
        template_dialog.wait_for()
        template_dialog.get_by_role('button',name='删除',exact=True).click()
        delete_dialog=page.get_by_role('dialog',name='删除模板')
        delete_dialog.get_by_role('button',name='删除',exact=True).click()
        delete_dialog.wait_for(state='detached')
        check('agent templates can be deleted and removed from local storage',
              page.evaluate('JSON.parse(localStorage.getItem("chuangjie.agents.prompt-templates.v1")).length===0') and
              template_dialog.get_by_text('还没有提示词模板',exact=True).is_visible())
        template_dialog.get_by_role('button',name='关闭',exact=True).click()
        template_dialog.wait_for(state='detached')
        check('the continued chat retains its stored ID and messages after reload',
              page.evaluate('JSON.parse(localStorage.getItem("chuangjie.agents.workspace.v1")).activeId')=='old-chat' and page.get_by_text('旧回复',exact=True).is_visible())
        page.evaluate('() => { window.__nativeConfirmCalled=false; window.confirm=()=>{window.__nativeConfirmCalled=true;return false} }')
        page.locator('.agents-conversation-row').filter(has_text='旧会话').locator('.agents-conversation-delete').click()
        page.locator('#agentDeleteConfirm').wait_for()
        check('agents delete conversations with an in-app confirmation','旧会话' in page.get_by_role('dialog',name='删除对话').inner_text())
        check('agents deletion never uses the browser confirm dialog',page.evaluate('window.__nativeConfirmCalled===false'))
        page.locator('#agentDeleteCancel').click()
        page.locator('#agentDeleteConfirm').wait_for(state='detached')
        check('agents keep the conversation after cancel',page.locator('.agents-conversation-row').filter(has_text='旧会话').count()==1)
        page.locator('.agents-conversation-row').filter(has_text='旧会话').locator('.agents-conversation-delete').click()
        page.locator('#agentDeleteConfirm').click()
        page.locator('#agentDeleteConfirm').wait_for(state='detached')
        check('agents remove the conversation and its local record after confirmation',page.locator('.agents-conversation-row').filter(has_text='旧会话').count()==0 and page.evaluate('JSON.parse(localStorage.getItem("chuangjie.agents.workspace.v1")).conversations.length')==0)
    finally:
        context.close()

def verify_model_manager(page):
    navigate(page,'models')
    sidebar=page.locator('#page-models .model-category-sidebar')
    check('model shell uses left-side categories',sidebar.is_visible() and sidebar.locator('.model-nav-item').count()==4)
    check('model sidebar marks one current category',sidebar.locator('.model-nav-item[aria-current=page]').count()==1 and '基础模型' in sidebar.locator('.model-nav-item[aria-current=page]').inner_text())
    sidebar_box=sidebar.bounding_box()
    content_box=page.locator('#page-models .model-workspace-content').bounding_box()
    check('model sidebar sits left of model content',sidebar_box['x']+sidebar_box['width']<=content_box['x']+1)
    check('model command bar no longer shows category tabs',page.locator('#page-models .model-workspace-content .lora-toolbar').is_visible() and page.locator('#tabs').count()==0 and page.locator('#page-models .subtabs-container').count()==0)
    for route, label, folder in [('models','基础模型','diffusion_models'),('model-lora','LoRA','loras'),('model-clip','文本编码器','text_encoders'),('model-vae','VAE','vae')]:
        navigate(page,route)
        page.locator(f'#page-{route}').get_by_role('button',name=f'打开{label}文件夹',exact=True).click()
        check(f'{route} opens the model subfolder',page.evaluate('folder=>{const last=__sent.at(-1); return last?.command==="folder.open" && last.payload.folder===folder}',f'mods\\{folder}'))
    navigate(page,'models')
    page.locator('#page-models .model-nav-item[aria-current=page]').focus()
    page.keyboard.press('ArrowUp')
    page.wait_for_selector('#page-model-lora.active')
    page.wait_for_timeout(80)
    check('model sidebar supports arrow-key navigation',page.evaluate('document.activeElement?.dataset.modelRoute==="model-lora"'))
    page.keyboard.press('ArrowDown')
    page.wait_for_selector('#page-models.active')
    page.wait_for_timeout(80)
    check('model sidebar restores focus after navigation',page.evaluate('document.activeElement?.dataset.modelRoute==="models"'))
    sidebar.locator('.model-nav-item').filter(has_text='LoRA').click()
    page.wait_for_selector('#page-model-lora.active')
    check('model sidebar navigates to LoRA',page.locator('#page-model-lora .model-nav-item[aria-current=page]').inner_text().startswith('LoRA'))
    for route, scope, prefix, filename in [
        ('models','model','model','fixture-main.safetensors'),
        ('model-clip','clip','modelClip','fixture-clip.safetensors'),
        ('model-vae','vae','modelVae','fixture-vae.safetensors'),
    ]:
        navigate(page,route)
        model_page=page.locator(f'#page-{route} [data-model-scope="{scope}"]')
        model_page.locator(f'[data-model-edit="{filename}"]').wait_for()
        check(f'{route} shows root models on overview',model_page.locator(f'[data-model-edit="{filename}"]').is_visible())
        model_page.locator(f'#{prefix}FilterUncategorized').click()
        item=model_page.locator(f'[data-model-edit="{filename}"]')
        item.wait_for()
        check(f'{route} opens the corresponding model scope',page.evaluate('(scope)=>__sent.some(({command,payload})=>command==="lora.request" && payload.scope===scope && payload.operation==="library")',scope))
        if scope!='model':
            continue
        model_page.locator(f'#{prefix}CreateCategory').click()
        page.locator(f'#{prefix}CategoryName').fill('隔离模型分类')
        page.locator(f'#{prefix}CategorySave').click()
        page.locator(f'#{prefix}CategorySave').wait_for(state='detached')
        item.click()
        page.locator(f'#{prefix}EditName').fill('隔离模型名称')
        page.locator(f'#{prefix}EditNotes').fill('隔离模型备注')
        page.get_by_label('隔离模型分类',exact=True).check()
        page.locator(f'#{prefix}EditSave').click()
        page.locator(f'#{prefix}EditSave').wait_for(state='detached')
        page.locator(f'#{prefix}FilterCategories').click()
        moved=model_page.locator('[data-model-edit="隔离模型分类/隔离模型名称/fixture-main.safetensors"]')
        page.wait_for_function('document.querySelector("#modelResults")?.getAttribute("aria-busy")==="false"')
        check('categorized model leaves the overview',moved.count()==0 and item.count()==0)
        model_page.get_by_role('button',name='进入分类：隔离模型分类').click()
        moved.wait_for()
        check('model category save and model moves use the scoped host',page.evaluate('()=>__sent.some(({command,payload})=>command==="lora.request" && payload.scope==="model" && payload.operation==="model" && payload.body.notes==="隔离模型备注" && payload.body.categories.length===1)'))

def main():
    OUT.mkdir(parents=True,exist_ok=True)
    (OUT/'images').mkdir(exist_ok=True)
    with sync_playwright() as p:
        cached=sorted((Path(os.environ['LOCALAPPDATA'])/'ms-playwright').glob('chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe'))
        browser=p.chromium.launch(headless=True,executable_path=str(cached[-1]) if cached else None)
        verify_first_install_ui(browser)
        verify_online_ai(browser)
        # Playwright's polling helper itself uses eval in page context. The served production CSP is asserted separately below.
        context=browser.new_context(viewport={'width':1280,'height':800},bypass_csp=True)
        context.add_init_script(f'({INIT})({json.dumps(STATE,ensure_ascii=False)})')
        page=context.new_page()
        page.route(COMFY_FIXTURE.rstrip('/')+'/**',lambda route:route.fulfill(status=200,content_type='text/html; charset=utf-8',body='<!doctype html><html><head><title>ComfyUI fixture</title></head><body><main><h1>隔离 ComfyUI 页面</h1></main></body></html>'))
        page.route('https://outputs.launcher.local/**',lambda route:route.fulfill(status=200,content_type='video/mp4',body=base64.b64decode('AAAAGGZ0eXBtcDQyAAAAAG1wNDJpc29t')))
        page.on('pageerror',lambda e:REPORT['errors'].append(str(e)))
        page.on('console',lambda m:REPORT['consoleErrors'].append(m.text) if m.type=='error' else None)
        page.on('request',lambda r:REPORT['externalRequests'].append(r.url) if not r.url.startswith((BASE,COMFY_FIXTURE,'https://outputs.launcher.local/','data:','blob:')) else None)
        try:
            page.goto(BASE)
            page.wait_for_selector('#homeStart:not(:disabled)')
            csp=page.locator('meta[http-equiv="Content-Security-Policy"]').get_attribute('content')
            check('served production CSP remains self-hosted and excludes eval', bool(csp) and "script-src 'self'" in csp and "'unsafe-eval'" not in csp)
            check('production React ready',page.evaluate("window.launcherUi?.version==='react-v3'"))
            check('one bridge listener under StrictMode',page.evaluate('__listeners.size===1'))
            primary=page.locator('.rail-button')
            check('launcher navigation opens the reorganized home and work canvas',primary.nth(0).inner_text().strip()=='启动台' and primary.nth(1).inner_text().strip()=='工作画布')
            check('canvas is the default launch destination',page.locator('.launch-destination-control [data-destination=canvas]').get_attribute('aria-pressed')=='true' and page.locator('.launch-destination-control [data-destination=browser]').get_attribute('aria-pressed')=='false')
            page.locator('.launch-destination-control [data-destination=browser]').click()
            page.wait_for_function('()=>__fixture.settings.launchDestination==="browser"')
            check('browser destination persists through the bridge',page.evaluate('__sent.some(x=>x.command==="settings.setValue"&&x.payload.name==="launchDestination"&&x.payload.value==="browser")'))
            page.locator('.launch-destination-control [data-destination=canvas]').click()
            page.wait_for_function('()=>__fixture.settings.launchDestination==="canvas"')
            check('home still exposes one backend launch action',page.locator('#homeStart').is_visible() and page.locator('#page-home [data-command="launcher.start"]').count()==1)
            navigate(page,'canvas')
            page.wait_for_selector('#page-canvas .tela-panel')
            check('Tela is the first work canvas tab by default',page.locator('#page-canvas [role=tab]').nth(0).get_attribute('aria-selected')=='true' and page.locator('#page-canvas [role=tab]').nth(0).inner_text().startswith('Tela 视频'))
            generation_modes=page.get_by_role('tablist',name='Tela 生成模式')
            generation_modes.get_by_role('tab',name='文生视频').click()
            text_only=page.get_by_role('button',name='选择素材').count()==0
            generation_modes.get_by_role('tab',name='首尾帧').click()
            frame_controls=page.get_by_label('首帧',exact=True).is_visible() and page.get_by_label('尾帧',exact=True).is_visible()
            generation_modes.get_by_role('tab',name='全参考').click()
            check('Tela mode tabs remain usable and expose the controls for each mode',text_only and frame_controls and page.get_by_role('button',name='选择素材').is_visible())
            page.get_by_role('button',name='选择素材').click()
            page.wait_for_selector('#page-canvas .tela-library-grid button')
            check('Tela loads shared image, video and audio material entries',page.locator('#page-canvas .tela-library-grid button').count()==3)
            check('Tela service status is shown in the host status line','Tela 已就绪' in page.locator('#page-canvas .tela-status').inner_text())
            for name in ['Tela 参考图','Tela 参考视频','Tela 参考音频']:
                page.locator('#page-canvas .tela-library-grid').get_by_role('button').filter(has_text=name).click()
            check('Tela keeps selected shared library references',page.locator('#page-canvas .tela-asset-chip').count()==3)
            page.get_by_role('button',name='高级参数').click()
            page.get_by_label('二采步数').fill('2')
            page.get_by_label('Tela 模型',exact=True).select_option('fixture-tela-model')
            page.get_by_label('二采放大模型').select_option('fixture-latent')
            page.get_by_label('视频时长').select_option('10')
            page.get_by_label('视频分辨率').select_option(label='1280×704')
            page.get_by_label('Tela 提示词').fill('cancel fixture')
            page.locator('#telaRender').click()
            page.get_by_role('button',name='取消 Tela 任务').wait_for()
            page.get_by_role('button',name='取消 Tela 任务').click()
            page.wait_for_function("__sent.some(({command})=>command==='tela.cancel')")
            check('Tela cancellation reaches the host bridge',page.evaluate("__sent.some(({command})=>command==='tela.cancel')"))
            page.get_by_label('Tela 提示词').fill('测试 Tela 成片生成')
            page.locator('#telaRender').click()
            page.wait_for_function("document.querySelector('#page-canvas .tela-result-video')!==null")
            payload=page.evaluate('__telaRender')
            check('Tela generation sends references and dynamic model and upscale settings',payload['model']=='fixture-tela-model' and payload['latentUpscaler']=='fixture-latent' and payload['durationSeconds']==10 and payload['width']==1280 and payload['height']==704 and len(payload['referenceAssetIds'])==3)
            check('Tela output media uses the managed output media URL',page.locator('#page-canvas .tela-preview-stage video').get_attribute('src')=='https://outputs.launcher.local/output_media/fixture-tela.mp4?version=1' and page.locator('#page-canvas .tela-live-preview').count()==0)
            page.evaluate('window.__failTelaFavorite=true')
            favorite_button=page.get_by_role('button',name='收藏到素材库',exact=True)
            favorite_button.click()
            page.wait_for_function("__sent.some(({command,payload})=>command==='tela.favoriteOutput'&&payload.name==='fixture-tela.mp4')")
            favorite_button.wait_for()
            check('Tela lets users retry an unsuccessful favorite request',favorite_button.is_enabled())
            favorite_button.click()
            saved_button=page.get_by_role('button',name='已收藏',exact=True)
            saved_button.wait_for()
            check('Tela favorites the chosen output without changing the active reference list',saved_button.is_disabled() and page.locator('#page-canvas .tela-asset-chip').count()==3)
            page.get_by_role('button',name='关闭素材库').click()
            page.get_by_role('button',name='选择素材').click()
            favorite_asset=page.locator('#page-canvas .tela-library-grid').get_by_role('button').filter(has_text='fixture-tela.mp4')
            favorite_asset.click()
            page.get_by_label('Tela 提示词').fill('复用收藏视频')
            page.locator('#telaRender').click()
            page.wait_for_function("__telaRender?.prompt==='复用收藏视频'")
            check('Tela can reuse a saved output through the shared material library','media:fixture-favorite/fixture-tela.mp4' in page.evaluate('__telaRender.referenceAssetIds'))
            page.locator('#page-canvas .tela-header-actions button').click()
            page.get_by_role('button',name='检查更新').click()
            page.wait_for_function("document.querySelector('#page-canvas .tela-update-panel').textContent.includes('发现 v0.5.27')")
            page.get_by_label('Tela 版本',exact=True).select_option('0.5.27')
            page.get_by_role('button',name='选择并安装').click()
            page.wait_for_function("__sent.some(({command,payload})=>command==='tela.installVersion'&&payload.version==='0.5.27'&&payload.variant==='cu134')")
            check('Tela version updates are manually selected and installed',page.evaluate("__sent.some(({command,payload})=>command==='tela.checkUpdates')&&__sent.some(({command,payload})=>command==='tela.installVersion'&&payload.version==='0.5.27')"))
            page.locator('#page-canvas [role=tab]').nth(1).click()
            check('original ComfyUI canvas remains available as the second tab',page.locator('#page-canvas [role=tab]').nth(1).get_attribute('aria-selected')=='true' and page.locator('#canvasStart').is_enabled() and page.locator('#comfyCanvas').count()==0)
            page.evaluate('(address)=>__emit({type:"snapshot",state:{running:true,launchState:"Running",comfyAddress:address}})',COMFY_FIXTURE)
            page.wait_for_selector('#comfyCanvas')
            page.frame_locator('#comfyCanvas').get_by_role('heading',name='隔离 ComfyUI 页面').wait_for()
            check('running canvas embeds the original local ComfyUI page',page.locator('#comfyCanvas').get_attribute('src')==COMFY_FIXTURE)
            check('canvas delegates local network access to ComfyUI', 'local-network-access' in page.locator('#comfyCanvas').get_attribute('allow'))
            page.evaluate('__emit({type:"status",message:"未运行",running:false,launchState:"Stopped",comfyAddress:null})')
            page.wait_for_function('document.querySelector("#comfyCanvas")===null')
            page.evaluate('(address)=>__emit({type:"snapshot",state:{running:true,launchState:"Running",comfyAddress:address}})','http://example.com/')
            page.wait_for_function('document.querySelector("#comfyCanvas")===null && !!document.querySelector("#canvasOpenBrowser")')
            check('non-loopback canvas URLs never load in the embedded frame',page.locator('#comfyCanvas').count()==0 and page.locator('#canvasOpenBrowser').is_visible())
            page.evaluate('__emit({type:"status",message:"未运行",running:false,launchState:"Stopped",comfyAddress:null})')
            navigate(page,'home')
            page.wait_for_selector('.home-device-panel[data-sampled=true]')
            panel=page.locator('.home-device-panel')
            readings=panel.locator('.device-reading')
            trigger=panel.locator('.device-style-trigger')
            check('home shows device metrics and preserves zero utilization',readings.all_text_contents()==['50%','0%','25%','48°C'])
            for style, label in [('precision','精密标尺'),('bars','经典柱状'),('rings','柔光环盘'),('energy','能量刻度'),('minimal','极简四列')]:
                trigger.click()
                device_option=page.get_by_role('menuitemradio',name=label)
                device_option.wait_for(state='visible')
                device_option.click()
                page.wait_for_timeout(40)
                check(f'home device style {style}',panel.get_attribute('data-device-style')==style and trigger.get_attribute('aria-label')=='设备状态样式，当前'+label)
                expected=['25%'] if style=='bars' else ['50%','0%','25%','48°' if style in ('precision','minimal') else '48°C']
                check(f'home device readings in {style}',readings.all_text_contents()==expected)
            trigger.press('Enter')
            page.get_by_role('menuitemradio',name='精密标尺').focus()
            page.keyboard.press('Enter')
            page.reload()
            page.wait_for_selector('.home-device-panel[data-sampled=true]')
            check('home remembers the keyboard-selected device style',panel.get_attribute('data-device-style')=='precision')
            trigger.click()
            page.get_by_role('menuitemradio',name='极简四列').click()
            page.evaluate("window.__noGpu=true; document.dispatchEvent(new Event('visibilitychange'))")
            panel.get_by_text('GPU 数据不可用',exact=True).wait_for()
            check('home shows memory with GPU metrics unavailable',readings.all_text_contents()==['50%','—','—','—'])
            page.evaluate("window.__noGpu=false; document.dispatchEvent(new Event('visibilitychange'))")
            verify_model_manager(page)
            navigate(page,'plugins')
            update_switch=page.get_by_role('switch',name='打开启动器时自动更新第三方插件')
            check('plugin page keeps its cached update time without refreshing',not page.evaluate('()=>__sent.some(({command})=>command==="plugins.refresh")') and '2026' in page.locator('#pluginRows tr').filter(has_text='FixturePlugin').locator('.date-col').inner_text())
            check('plugin update defaults on and manual refresh is available',update_switch.get_attribute('aria-checked')=='true' and page.locator('#refreshPlugins').is_enabled())
            page.locator('#refreshPlugins').click()
            check('manual plugin refresh dispatches exactly once',page.evaluate('()=>__sent.filter(({command})=>command==="plugins.refresh").length===1'))
            update_switch.click()
            page.wait_for_function('()=>__sent.some(({command,payload})=>command==="settings.setValue" && payload.name==="autoUpdatePlugins" && payload.value===false)')
            page.wait_for_function('()=>document.querySelector("[data-toggle=autoUpdatePlugins]")?.getAttribute("aria-checked")==="false"')
            check('plugin auto-update choice persists through the settings bridge',update_switch.get_attribute('aria-checked')=='false')
            navigate(page,'environment')
            check('dedicated environment route remains connected to environment selection',page.locator('#page-environment #profileSelect').is_visible() and page.locator('#page-environment #packageRows').is_visible())
            navigate(page,'python')
            check('environment tabs show kernel and three components',page.locator('#versionTabs [role=tab]').all_text_contents()==['ComfyUI 内核','环境设置','Python','CUDA','Git'])
            check('plugin management has a permanent primary sidebar route',page.locator('#mainNavigation').get_by_role('button',name='插件管理').is_visible())
            check('dependency page removed from production',page.locator('#page-packages').count()==0)
            for alias in ['packages','dependencies']:
                page.evaluate('(route)=>launcherUi.navigate(route)',alias)
                page.wait_for_selector('#page-environment.active')
                check(alias+' legacy package route opens the production environment manager',page.locator('#page-environment #packageRows').is_visible())
            check('official publication time takes precedence',page.locator('#versionRows tr').filter(has_text='v0.46.0').locator('time').inner_text()=='2026-12-02 04:07:00')
            fallback=page.locator('#versionRows tr').filter(has_text='v0.45.0')
            check('missing publication time shows labeled Beijing commit time',fallback.locator('time').inner_text()=='2026-11-21 02:08:00' and '（Git 提交时间）' in fallback.inner_text())
            for theme in ['gold','aurora','nebula','light']:
                page.evaluate('(theme)=>__emit({type:"snapshot",state:{theme}})',theme)
                page.wait_for_timeout(180)
                for route in ROUTES:
                    navigate(page,route)
                    check(f'{theme}/{route}/only active page',page.locator('.page.active').count()==1)
                    check(f'{theme}/{route}/visible',page.locator(f'#page-{route}').is_visible())
                    check(f'{theme}/{route}/no root overflow',page.evaluate('document.documentElement.scrollWidth<=innerWidth && document.documentElement.scrollHeight<=innerHeight'))
                    check(f'{theme}/{route}/unique IDs',page.evaluate('(()=>{const ids=[...document.querySelectorAll("[id]")].map(x=>x.id);return new Set(ids).size===ids.length})()'))
                    if route in ['models','model-clip','model-vae']:check(f'{route}/model manager controls',page.locator(f'#page-{route} [data-model-scope]').get_by_role('button',name='创建分类').is_visible())
                    if route in ['models','model-clip','model-vae','model-lora']:
                        check(f'{theme}/{route}/model side navigation',page.locator(f'#page-{route} .model-category-sidebar').is_visible() and page.locator(f'#page-{route} .model-nav-item').count()==4)
                    if route=='materials':
                        check(f'{theme}/materials/search',page.locator('#materialSearch').is_visible())
                        check(f'{theme}/materials/create-category',page.locator('#createMaterialCategory').is_visible())
                        check(f'{theme}/materials/no manual add tab',page.locator('#page-materials #addMaterial').count()==0 and page.locator('#page-materials .filter-tabs').count()==0)
                    if route=='material-output':
                        check(f'{theme}/material-output/output gallery',page.locator('#page-material-output .output-gallery').is_visible() and page.locator('#page-material-output .output-image-card').count()==4)
                        check(f'{theme}/material-output/output tabs',page.locator('#page-material-output [id^="materialTabs-"] [role=tab]').count()==2)
                    page.screenshot(path=str(OUT/'images'/f'{theme}-{route}.png'))
                navigate(page,'home')
                geom=page.evaluate("Object.fromEntries(['.titlebar','.launch-scene','.home-device-panel','.home-environment','.statusbar'].map(s=>{const r=document.querySelector(s).getBoundingClientRect();return[s,[r.x,r.y,r.width,r.height]]}))")
                REPORT['geometry'][theme]=geom
                home, device, environment = (geom[selector] for selector in ('.launch-scene','.home-device-panel','.home-environment'))
                check(f'home dashboard covers its available width/{theme}',home[2] > 700 and device[2] > 260 and environment[2] > 260 and home[1] < device[1] and environment[0] > device[0])
            navigate(page,'materials')
            page.locator('#createMaterialCategory').click()
            page.locator('#materialCategoryName').fill('验证分类')
            check('materials category editor has no parent selector',page.locator('#materialCategoryParent').count()==0)
            page.locator('#materialCategorySave').click()
            page.wait_for_timeout(120)
            check('materials create category uses local host',page.locator('#page-materials').get_by_text('验证分类',exact=True).count()>=1 and page.evaluate('__sent.some(x=>x.command==="materials.request"&&x.payload.operation==="category.save")'))
            drag_materials(page,['验证素材.png'],'dragover')
            overlay=page.locator('#page-materials .materials-drop-overlay')
            overlay.wait_for(state='visible')
            check('materials drag highlight',overlay.get_attribute('role')=='status' and overlay.inner_text()=='松开鼠标导入图片')
            drag_materials(page,['验证素材.png'])
            page.wait_for_selector('#materialUploadForm')
            check('materials upload image preview',page.locator('.material-upload-preview img').evaluate('async image=>{await image.decode();return image.naturalWidth===80 && image.naturalHeight===64}'))
            page.wait_for_timeout(220)
            check('materials preview left of fields',page.locator('.material-upload-layout').evaluate('node=>node.querySelector(".material-upload-preview").getBoundingClientRect().right<=node.querySelector(".material-upload-fields").getBoundingClientRect().left'))
            page.locator('#materialUploadName').fill('验证素材')
            page.locator('#materialUploadNote').fill('仅保存在本机')
            page.screenshot(path=str(OUT/'images'/'materials-upload.png'))
            page.locator('#materialUploadSave').click()
            page.wait_for_timeout(120)
            check('materials add stays local',page.locator('#materialFilterPanel').get_by_text('验证素材',exact=True).count()>=1)
            check('materials prompt saved by synthetic host without production browser cache',page.evaluate('JSON.parse(localStorage.getItem("__synthetic_materials")).materials.some(item=>item.name==="验证素材"&&item.note==="仅保存在本机")&&!localStorage.getItem("chuangjie.materials.library.v1")'))
            page.locator('#materialSearch').fill('不存在的素材')
            page.wait_for_timeout(120)
            check('materials search filters local records',page.locator('#materialFilterPanel').get_by_text('没有匹配的素材。',exact=True).count()==1)
            page.locator('#materialSearch').fill('')
            page.reload()
            page.wait_for_function('() => window.launcherUi?.version==="react-v3"')
            navigate(page,'materials')
            page.get_by_role('button',name='编辑素材：验证素材',exact=True).click()
            check('materials name and prompt survive reload',page.locator('#materialEditName').input_value()=='验证素材' and page.locator('#materialEditNote').input_value()=='仅保存在本机')
            page.keyboard.press('Escape')
            page.wait_for_selector('#materialEditForm',state='detached')
            drag_materials(page,['队列第一张.png','队列取消项.png'])
            page.wait_for_selector('#materialUploadForm')
            check('materials queue prefilled filename',page.locator('#materialUploadName').input_value()=='队列第一张')
            page.locator('#materialUploadSave').click()
            page.wait_for_function('() => document.querySelector("#materialUploadName")?.value==="队列取消项"')
            page.set_viewport_size({'width':600,'height':800})
            page.wait_for_timeout(220)
            check('materials narrow dialog fits viewport',page.locator('.material-upload-dialog').evaluate('node=>{const rect=node.getBoundingClientRect();return rect.left>=0&&rect.right<=innerWidth&&node.scrollWidth<=node.clientWidth}'))
            page.keyboard.press('Escape')
            page.wait_for_selector('#materialUploadForm',state='detached')
            page.set_viewport_size({'width':1280,'height':800})
            check('materials queue only saves confirmed images',page.evaluate('(()=>{const items=JSON.parse(localStorage.getItem("__synthetic_materials")).materials;return items.length===2&&items.some(item=>item.name==="队列第一张")&&!items.some(item=>item.name==="队列取消项")})()'))
            page.evaluate('''()=>{
              window.__nativeFileReader=window.FileReader;
              window.FileReader=class extends window.__nativeFileReader {
                readAsDataURL(file){setTimeout(()=>super.readAsDataURL(file),file.name.includes("慢")?450:80)}
              };
            }''')
            replacement=bytes(page.evaluate('''()=>{
              const canvas=document.createElement("canvas");canvas.width=12;canvas.height=10;
              canvas.getContext("2d").fillStyle="#ff0000";canvas.getContext("2d").fillRect(0,0,12,10);
              return Array.from(atob(canvas.toDataURL().split(",")[1]),c=>c.charCodeAt(0));
            }'''))
            page.get_by_role('button',name='编辑素材：验证素材',exact=True).click()
            page.locator('#materialEditCoverInput').set_input_files({'name':'慢读取.png','mimeType':'image/png','buffer':replacement})
            check('materials replacement cannot save before reading completes',page.locator('#materialEditSave').is_disabled())
            page.locator('#materialEditForm').get_by_role('button',name='取消',exact=True).click()
            page.wait_for_selector('#materialEditForm',state='detached')
            page.get_by_role('button',name='编辑素材：队列第一张',exact=True).click()
            original_cover=page.locator('.library-editor-preview img').get_attribute('src')
            page.wait_for_timeout(600)
            check('materials cancelled replacement cannot leak into another material',page.locator('.library-editor-preview img').get_attribute('src')==original_cover and page.locator('#materialEditName').input_value()=='队列第一张')
            page.locator('#materialEditCoverInput').set_input_files({'name':'慢旧图.png','mimeType':'image/png','buffer':base64.b64decode(original_cover.split(',',1)[1])})
            page.locator('#materialEditCoverInput').set_input_files({'name':'快新图.png','mimeType':'image/png','buffer':replacement})
            page.wait_for_function('() => document.querySelector("#materialEditSave")?.disabled===false')
            page.wait_for_timeout(600)
            check('materials latest selected replacement owns the preview',page.locator('.library-editor-preview img').evaluate('async image=>{await image.decode();return image.naturalWidth===12&&image.naturalHeight===10}'))
            page.locator('#materialEditForm').get_by_role('button',name='取消',exact=True).click()
            page.wait_for_selector('#materialEditForm',state='detached')
            page.evaluate('() => { window.FileReader=window.__nativeFileReader }')
            drag_materials(page,['非图片.txt'])
            page.wait_for_timeout(120)
            check('materials rejects non-images',page.locator('#materialUploadForm').count()==0)
            drag_materials(page,['超限图片.png'],oversized=True)
            page.wait_for_timeout(120)
            check('materials oversized image does not enter queue',page.locator('#materialUploadForm').count()==0 and page.locator('.materials-summary').inner_text().find('64 MB')>=0)
            page.evaluate('localStorage.setItem("chuangjie.materials.library.v1","{broken")')
            legacy_page=context.new_page()
            legacy_page.goto(BASE);legacy_page.wait_for_selector('#homeStart');navigate(legacy_page,'materials')
            legacy_page.wait_for_function('() => document.querySelector("#createMaterialCategory")?.disabled===false')
            check('materials corrupt legacy cache is retained and not marked migrated',legacy_page.evaluate('localStorage.getItem("chuangjie.materials.library.v1")==="{broken"&&!JSON.parse(localStorage.getItem("__synthetic_materials")).legacyImported') and '旧版素材缓存格式无效' in legacy_page.locator('.materials-summary').inner_text())
            legacy_page.evaluate('localStorage.removeItem("chuangjie.materials.library.v1")')
            legacy_page.close()
            page.evaluate('window.__holdMaterials=true')
            page.locator('#createMaterialCategory').click()
            page.locator('#materialCategoryName').fill('后台父分类')
            page.locator('#materialCategorySave').click()
            page.wait_for_selector('#materialCategoryForm',state='detached')
            check('materials category save closes before host response',page.evaluate('__heldMaterials.length===1') and page.locator('#createMaterialCategory').is_enabled())
            page.get_by_role('button',name='进入分类：后台父分类',exact=True).click()
            page.locator('#createMaterialCategory').click()
            page.locator('#materialCategoryName').fill('后台子分类')
            page.locator('#materialCategorySave').click()
            page.wait_for_selector('#materialCategoryForm',state='detached')
            page.get_by_role('button',name='进入分类：后台子分类',exact=True).click()
            drag_materials(page,['后台图片.png'])
            page.wait_for_selector('#materialUploadForm')
            page.locator('#materialUploadSave').click()
            page.wait_for_selector('#materialUploadForm',state='detached')
            check('materials upload closes and appears while previous sync is held',page.locator('#page-materials .material-image-card').filter(has_text='后台图片').count()==1 and page.evaluate('__heldMaterials.length===1'))
            navigate(page,'home');navigate(page,'materials')
            check('materials navigation remains usable during sync',page.locator('#page-materials.active').count()==1)
            page.locator('.materials-page .breadcrumbs').get_by_role('button',name='返回上一级').click()
            page.locator('.materials-page .breadcrumbs').get_by_role('button',name='返回上一级').click()
            page.locator('.materials-category-card').filter(has_text='后台父分类').get_by_role('button',name='编辑').click()
            page.locator('#materialCategoryDelete').click()
            check('materials recursive delete confirmation explains full scope','全部图片、子分类和文件夹' in page.locator('#materialConfirmCopy').inner_text())
            page.locator('#materialConfirmDelete').click()
            page.wait_for_selector('#materialConfirmDelete',state='detached')
            check('materials delete closes immediately and removes its optimistic tree',page.locator('#page-materials .materials-category-card').filter(has_text='后台父分类').count()==0 and page.locator('#page-materials .material-image-card').filter(has_text='后台图片').count()==0)
            page.locator('#createMaterialCategory').click()
            page.locator('#materialCategoryName').fill('独立分类')
            page.locator('#materialCategorySave').click()
            page.wait_for_selector('#materialCategoryForm',state='detached')
            page.get_by_role('button',name='编辑素材：验证素材',exact=True).click()
            page.locator('#materialEditNote').fill('等待同步时仍可修改提示词')
            page.locator('#materialEditSave').click()
            page.wait_for_selector('#materialEditForm',state='detached')
            page.get_by_role('button',name='编辑素材：队列第一张',exact=True).click()
            page.locator('#materialEditNote').fill('此新草稿不能被后台回调关闭')
            page.evaluate('()=>{window.__holdMaterials=false;window.__heldMaterials.shift()()}')
            page.wait_for_function('() => document.querySelector(".materials-page")?.dataset.syncPending==="0"')
            check('materials previous sync never closes a newer editor',page.locator('#materialEditNote').input_value()=='此新草稿不能被后台回调关闭')
            check('materials serial queue persists later edits and recursive deletion',page.evaluate('(()=>{const data=JSON.parse(localStorage.getItem("__synthetic_materials"));return !data.categories.some(x=>x.name.startsWith("后台"))&&!data.materials.some(x=>x.name==="后台图片")&&data.categories.some(x=>x.name==="独立分类")&&data.materials.some(x=>x.name==="验证素材"&&x.note==="等待同步时仍可修改提示词")})()'))
            page.locator('#materialEditForm').get_by_role('button',name='取消',exact=True).click()
            page.wait_for_selector('#materialEditForm',state='detached')
            page.evaluate('window.__failMaterialNext=true')
            page.get_by_role('button',name='编辑素材：验证素材',exact=True).click()
            page.locator('#materialEditNote').fill('失败时保留的提示词')
            page.locator('#materialEditSave').click()
            page.wait_for_selector('#materialEditForm',state='detached')
            page.wait_for_selector('.materials-sync-recovery')
            check('materials failed background sync keeps recoverable edits without blocking',page.locator('#createMaterialCategory').is_enabled() and '隔离测试文件占用' in page.locator('.materials-summary').inner_text())
            page.get_by_role('button',name='编辑素材：验证素材',exact=True).click()
            check('materials failed save retains the entered prompt',page.locator('#materialEditNote').input_value()=='失败时保留的提示词')
            page.locator('#materialEditNote').fill('修正后重新同步')
            page.locator('#materialEditSave').click()
            page.wait_for_selector('#materialEditForm',state='detached')
            check('materials editing a failed draft does not implicitly retry an uncertain write',page.locator('.materials-sync-recovery').count()==1)
            page.locator('.materials-sync-recovery').get_by_role('button',name='重试同步',exact=True).click()
            page.wait_for_function('() => document.querySelector(".materials-page")?.dataset.syncPending==="0"')
            check('materials explicit retry rereads revision and preserves the newest correction',page.evaluate('JSON.parse(localStorage.getItem("__synthetic_materials")).materials.some(x=>x.name==="验证素材"&&x.note==="修正后重新同步")'))
            page.evaluate('''() => {
              const material=JSON.parse(localStorage.getItem("__synthetic_materials")).materials.find(item=>item.name==="验证素材");
              window.__shareDefaults={selection:{all:false,categories:{},materials:{[material.id]:true}},duration:15,unit:"minutes",note:"上次分享",hasPassword:true};
            }''')
            page.locator('#openMaterialShare').click()
            page.wait_for_selector('#startMaterialShare')
            check('share restores the last selected material',page.locator('#page-materials .material-image-card.share-selected').filter(has_text='验证素材').count()==1)
            page.locator('.materials-category-card').get_by_role('button',name='独立分类',exact=True).click()
            page.locator('.materials-page .breadcrumbs').get_by_role('button',name='返回上一级').click()
            check('share selection survives navigation between folders',page.locator('#page-materials .material-image-card.share-selected').filter(has_text='验证素材').count()==1)
            page.locator('#shareAllMaterials').click()
            check('share all selects all displayed images',page.locator('#page-materials .material-image-card.share-selected').count()==page.locator('#page-materials .material-image-card').count())
            page.get_by_role('button',name='选择素材：验证素材',exact=True).click()
            page.locator('#startMaterialShare').click()
            check('share settings restore duration, note and password option',page.get_by_role('spinbutton',name='分享时间').input_value()=='15' and page.get_by_label('分享时间单位').input_value()=='minutes' and page.get_by_label('分享备注（选填）').input_value()=='上次分享' and page.get_by_label('沿用上次密码').is_checked())
            page.get_by_role('button',name='创建分享链接',exact=True).click()
            page.get_by_label('分享链接').wait_for()
            check('share manager receives the new link and all-mode exclusion is sent',page.get_by_label('分享链接').input_value().endswith('/s/fixture-share/') and page.evaluate('__shareDraft.selection.all && Object.values(__shareDraft.selection.materials).includes(false) && __shareDraft.reusePassword'))
            page.get_by_role('dialog',name='分享记录').locator('.dialog-actions').get_by_role('button',name='完成',exact=True).click()
            navigate(page,'plugins')
            for repository in ['git@github.com:owner/repo.git', 'D:/isolated/local-plugin']:
                page.locator('#pluginUrl').fill(repository)
                before=page.evaluate('__sent.filter(x=>x.command==="plugins.install").length')
                page.locator('#installPlugin').click()
                check('repository form accepts '+repository,page.evaluate('__sent.filter(x=>x.command==="plugins.install").length')==before+1)
            navigate(page,'settings')
            field=page.locator('#proxyAddress');field.fill('http://127.0.0.1:7890')
            page.evaluate('__emit({type:"snapshot",state:{settings:{autoOpenBrowser:true,browserPath:"",network:{proxyAddress:"host-refresh",pipIndexUrl:"https://pypi.org/simple"}}}})')
            page.wait_for_timeout(50)
            check('snapshot does not overwrite active draft',field.input_value()=='http://127.0.0.1:7890')
            before=page.evaluate('__sent.filter(x=>x.command==="settings.setValue"&&x.payload.name==="proxyAddress").length')
            field.press('Tab');page.wait_for_timeout(100)
            check('one explicit save',page.evaluate('__sent.filter(x=>x.command==="settings.setValue"&&x.payload.name==="proxyAddress").length')==before+1)
            for old_theme in ['Graphite', 'Ink', 'dArK']:
                page.evaluate('(theme)=>__emit({type:"snapshot",state:{theme}})', old_theme)
                page.locator('#workspaceTheme').wait_for()
                check(f'legacy {old_theme} maps to black and gold', page.locator('html').get_attribute('data-theme') == 'gold' and page.locator('#workspaceTheme').get_attribute('data-current-theme') == 'gold' and page.locator('#themeSelector').get_attribute('data-current-theme') == 'gold')
            page.evaluate('__emit({type:"snapshot",state:{theme:"gold"}})')
            theme_trigger = page.locator('#workspaceTheme')
            theme_trigger.wait_for()
            check('closed theme selector shows only the current theme', page.get_by_role('menu').count() == 0 and theme_trigger.get_attribute('aria-label') == '切换主题，当前黑曜鎏金')
            theme_trigger.press('Enter')
            menu = page.get_by_role('menu')
            menu.wait_for()
            check('expanded theme selector lists all four themes', menu.get_by_role('menuitemradio').count() == 4 and menu.locator('[data-theme-choice]').all_text_contents() == ['黑曜鎏金','极光冰境','绮紫星轨','云水青瓷'])
            page.keyboard.press('Escape')
            menu.wait_for(state='hidden')
            check('theme selector restores focus on Escape', theme_trigger.evaluate('node=>node===document.activeElement'))
            theme_trigger.click()
            menu.locator('[data-theme-choice=aurora]').click()
            menu.wait_for(state='hidden')
            check('theme applies and persists through the existing host bridge', page.locator('html').get_attribute('data-theme') == 'aurora' and page.evaluate('__fixture.theme==="aurora"') and page.locator('#workspaceTheme').get_attribute('data-current-theme') == 'aurora' and page.locator('#themeSelector').get_attribute('data-current-theme') == 'aurora')
            page.evaluate('''async()=>{for(let i=0;i<10;i++){launcherUi.navigate(i%2?'settings':'home');await new Promise(r=>setTimeout(r,85));if(document.querySelectorAll('.page:not([hidden])').length>2)throw Error('too many surfaces')}launcherUi.navigate('settings')}''')
            page.wait_for_timeout(350)
            check('rapid switch latest target',page.locator('#page-settings.active').count()==1 and page.locator('.page:not([hidden])').count()==1)
            check('no focusable departing surface',page.evaluate('[...document.querySelectorAll(".page:not(.active)")].every(p=>p.inert)'))
            for _ in range(6): page.locator('.navigation-toggle').click()
            check('sidebar animation follows the final repeated toggle state',page.locator('.navigation-toggle').get_attribute('aria-expanded')=='true')
            page.locator('.navigation-toggle').click()
            check('desktop navigation can collapse without blocking page content',page.locator('.navigation-toggle').get_attribute('aria-expanded')=='false' and page.locator('#page-settings').is_visible())
            page.locator('.navigation-toggle').click()
            navigate(page,'console');page.evaluate('__emit({type:"logs",logs:Array.from({length:200},(_,i)=>"日志 "+i)})');page.wait_for_timeout(100)
            check('console follows tail',page.locator('#page-console').evaluate('e=>Math.abs(e.scrollHeight-e.clientHeight-e.scrollTop)<2'))
            navigate(page,'home');page.evaluate('__emit({type:"log",line:"hidden console update"})');page.wait_for_timeout(100)
            check('hidden logs do not scroll home',page.locator('#page-home').evaluate('e=>e.scrollTop===0'))
            for state in ['Starting','Running','Stopped']:
                page.evaluate('(s)=>__emit({type:"status",message:s,launchState:s,running:s==="Running"})',state);page.wait_for_timeout(50)
                if state=='Stopped':
                    check('stop control/Stopped',page.locator('#stopButton').count()==0 and page.locator('#homeStart').is_enabled())
                else:
                    check(f'stop control/{state}',page.locator('#stopButton').is_enabled())
            page.evaluate('__emit({type:"progress",percent:63,detail:"下载并安装 PyTorch",bytesPerSecond:2621440,remainingSeconds:120})');page.wait_for_selector('#dependencyTrack')
            check('real percent label contract',page.locator('#dependencyPercent').inner_text()=='总进度 63%')
            page.evaluate('__emit({type:"progress",percent:2,detail:"https://invalid/long.whl"})');page.wait_for_timeout(50)
            check('initialization monotonic and sanitized',page.locator('#dependencyPercent').inner_text()=='总进度 63%' and '.whl' not in page.locator('#dependencyDetail').inner_text())
            page.evaluate('__emit({type:"progress",operation:"pluginUpdate",title:"插件更新",detail:"正在下载"});__emit({type:"progress",operation:"launcherUpdate",version:"0.3.9",percent:42,detail:"下载更新"})');page.wait_for_timeout(50)
            check('concurrent progress last task',page.locator('#dependencyName').inner_text()=='启动器更新 0.3.9')
            page.evaluate('__emit({type:"progressDone",operation:"launcherUpdate"})');page.wait_for_timeout(50)
            check('underlying progress restored',page.locator('#dependencyName').inner_text()=='插件更新')
            page.evaluate('__emit({type:"progressDone",operation:"pluginUpdate"});__emit({type:"progressDone"})');page.wait_for_timeout(250)
            check('progress backdrop removed',page.locator('[role=dialog]').count()==0)
            page.evaluate('__emit({type:"progress",operation:"componentUpdate",title:"安装 llama-cpp-python",detail:"正在下载环境组件",percent:41})')
            page.wait_for_selector('#dependencyPercent')
            check('component progress applies to the current file',page.locator('#dependencyPercent').inner_text()=='当前文件 41%')
            page.evaluate('__emit({type:"progress",operation:"componentUpdate",title:"安装 llama-cpp-python",detail:"正在构建依赖的 Wheel"})')
            page.locator('#dependencyPercent').wait_for(state='detached')
            check('component installation clears completed download metrics',page.get_by_role('dialog').get_by_text('正在构建依赖的 Wheel',exact=True).filter(visible=True).count()==1)
            page.evaluate('__emit({type:"progressDone",operation:"componentUpdate"})')
            page.get_by_role('dialog').wait_for(state='hidden')
            page.emulate_media(reduced_motion='reduce');navigate(page,'settings')
            check('reduced motion',page.locator('.launcher').get_attribute('data-reduced-motion')=='true')
            check('reduced transition transform',page.locator('#page-settings').evaluate('e=>getComputedStyle(e).transform') in ['none','matrix(1, 0, 0, 1, 0, 0)'])
            for width,height in [(1040,680),(1600,900),(1280,800)]:
                page.set_viewport_size({'width':width,'height':height});navigate(page,'home')
                check(f'viewport {width}x{height}',page.locator('.statusbar').evaluate('e=>e.getBoundingClientRect().bottom<=innerHeight+.5') and page.evaluate('document.documentElement.scrollWidth<=innerWidth'))
            navigate(page,'advanced')
            check('attention placeholder permits automatic check',page.evaluate('__sent.some(x=>x.command==="attention.check")'))
            port=page.locator('[data-setting="port"]')
            port.fill('09000');port.press('Tab');page.wait_for_timeout(100)
            check('normalized port acknowledgement',port.input_value()=='9000')
            page.locator('[data-command="settings.reset"]').click();page.wait_for_timeout(100)
            check('reset replaces committed port draft',port.input_value()=='8188')
            port.focus();port.press('Tab');page.wait_for_timeout(60)
            check('reset is not undone by blur',page.evaluate('__fixture.launch.port===8188'))
            page.evaluate('window.__holdSettings=true')
            port.fill('9001');port.press('Tab')
            submitted=page.evaluate('__sent.filter(x=>x.command==="settings.setValue"&&x.payload.name==="port").at(-1).payload.editId')
            port.fill('9002')
            page.evaluate('(editId)=>{__emit({type:"snapshot",state:{launch:{...__fixture.launch,port:9001}}});__emit({type:"settingSaved",editId,value:"9001"})}',submitted)
            page.wait_for_timeout(100)
            check('new edit survives earlier normalized acknowledgement',port.input_value()=='9002')
            page.evaluate('window.__holdSettings=false')
            port.press('Tab');page.wait_for_timeout(100)
            navigate(page,'settings')
            check('settings offer ten mirror channels',page.locator('#mirrorSources nav button').count()==10)
            page.evaluate('window.__largeLora=Array.from({length:1000},(_,i)=>({id:"fixture-"+i,file:"fixture-"+i+".safetensors",name:"LoRA "+i,revision:1,categories:[],notes:"",trigger:"",cover:null}))')
            navigate(page,'model-lora')
            page.wait_for_selector('#page-model-lora .lora-card')
            check('LoRA root filter has one all-category label',page.locator('#page-model-lora').get_by_text('全部分类',exact=True).count()==1)
            check('LoRA root breadcrumb hidden',page.locator('#loraBreadcrumbs').is_hidden())
            check('LoRA overview shows models without categories',page.locator('#page-model-lora .lora-card').count()==24)
            page.locator('#loraFilterUncategorized').click();page.wait_for_selector('#page-model-lora .lora-card')
            check('1000 LoRA records render one bounded page',page.locator('#page-model-lora .lora-card').count()==24 and '1000' in page.locator('#loraPageInfo').inner_text())
            page.locator('#loraNext').click();page.wait_for_timeout(150)
            check('large library next page',page.locator('#page-model-lora .lora-card').count()==24 and '第 2 页' in page.locator('#loraPageInfo').inner_text())
            page.locator('#loraSearch').fill('LoRA 999');page.wait_for_timeout(450)
            check('large library filtered query',page.locator('#page-model-lora .lora-card').count()==1 and '共 1 个' in page.locator('#loraPageInfo').inner_text())
            page.locator('#loraSearch').fill('does-not-exist');page.wait_for_timeout(450)
            page.wait_for_selector('.lora-empty')
            check('LoRA empty result reaches footer',page.locator('#page-model-lora').evaluate('e=>{const empty=e.querySelector(".lora-empty").getBoundingClientRect(),footer=e.querySelector("#loraPagination").getBoundingClientRect();return Math.abs(footer.top-empty.bottom)<2}'))
            check('LoRA pagination reaches footer',page.locator('#page-model-lora').evaluate('e=>{const b=e.getBoundingClientRect(),t=e.querySelector("#loraPagination").getBoundingClientRect();return b.bottom-t.bottom<70}'))
            page.locator('#loraSearch').fill('LoRA 999');page.wait_for_timeout(450)
            for attempt in range(3):
                page.locator('[data-lora-edit="fixture-999"]').click();page.wait_for_selector('#loraEditDialog[data-state="open"]')
                page.locator('#loraEditCancel').click();page.wait_for_selector('#loraEditDialog',state='detached')
                check(f'LoRA repeated dialog close {attempt}',page.locator('.lora-live-overlay').count()==0)
            page.locator('#loraSearch').fill('')
            page.wait_for_selector('[data-lora-edit="fixture-0"]')
            page.evaluate('''() => {
              const identity={comfyPath:__fixture.environment.comfyPath,environmentId:__fixture.currentProfileId,libraryPath:'X:/isolated/library',userDirectory:'X:/isolated/user',userId:'default'};
              window.__oldLoraDraftKey='chuangjie-launcher-lora-draft:v1:'+encodeURIComponent(JSON.stringify(identity))+':lora:fixture-0';
              localStorage.setItem(__oldLoraDraftKey,JSON.stringify({version:1,kind:'lora',base:__largeLora[0],values:{name:'旧草稿不能恢复',notes:'旧草稿',trigger:'',categories:[],cover:null},needsReview:true,identity,updatedAt:1}));
            }''')
            page.locator('[data-lora-edit="fixture-0"]').click()
            check('LoRA ignores legacy drafts and has no review gate',page.locator('#loraEditName').input_value()=='LoRA 0' and page.locator('#loraEditLatest').count()==0 and page.locator('#loraEditReview').count()==0 and page.locator('#loraEditSave').is_enabled())
            page.locator('#loraEditNotes').fill('取消的内容不应恢复')
            page.locator('#loraEditCancel').click();page.wait_for_selector('#loraEditDialog',state='detached')
            page.locator('[data-lora-edit="fixture-0"]').click()
            check('LoRA cancel discards unsubmitted form values',page.locator('#loraEditNotes').input_value()=='')
            check('LoRA local draft list and discard controls are removed',page.locator('#loraLocalDrafts').count()==0 and page.locator('#loraEditDiscard').count()==0)
            page.locator('#loraEditCancel').click();page.wait_for_selector('#loraEditDialog',state='detached')
            page.locator('#createLoraCategory').click()
            page.locator('#loraCategoryName').fill('取消的分类')
            page.locator('#loraCategoryCancel').click();page.wait_for_selector('#loraCategoryDialog',state='detached')
            page.locator('#createLoraCategory').click()
            check('new category opens empty without restoring a draft',page.locator('#loraCategoryName').input_value()=='' and page.locator('#loraCategoryLatest').count()==0 and page.locator('#loraCategoryReview').count()==0)
            page.locator('#loraCategoryName').fill('直接保存分类')
            page.locator('#loraCategorySave').click();page.wait_for_selector('#loraCategoryDialog',state='detached')
            page.wait_for_function('() => (__loraCategories||[]).some(item=>item.name==="直接保存分类")')
            check('category saves directly with one mutation',page.evaluate('__sent.filter(item=>item.command==="lora.request"&&item.payload.operation==="category").length')==1)
            page.evaluate('window.__holdLora=true;window.__heldLora=[]')
            page.locator('[data-lora-edit="fixture-0"]').click()
            page.locator('#loraEditName').fill('后台 LoRA')
            page.locator('#loraEditSave').click()
            page.wait_for_selector('#loraEditDialog',state='detached')
            check('LoRA save closes before the host replies and does not lock the page',page.evaluate('__heldLora.length===1') and page.locator('#createLoraCategory').is_enabled() and page.locator('#loraNext').is_enabled())
            page.locator('[data-lora-edit="fixture-1"]').click()
            page.locator('#loraEditNotes').fill('下一条后台提示词')
            page.locator('#loraEditSave').click()
            page.wait_for_selector('#loraEditDialog',state='detached')
            check('LoRA next record queues without waiting for earlier sync',page.evaluate('__heldLora.length===1'))
            page.locator('[data-lora-edit="fixture-2"]').click()
            page.locator('#loraEditNotes').fill('新编辑框保持不变')
            page.evaluate('()=>{window.__holdLora=false;window.__heldLora.shift()()}')
            page.wait_for_function('() => window.__largeLora.some(x=>x.id==="fixture-1"&&x.notes==="下一条后台提示词")')
            check('LoRA background acknowledgements keep the newer form values',page.locator('#loraEditNotes').input_value()=='新编辑框保持不变')
            page.locator('#loraEditCancel').click()
            page.wait_for_selector('#loraEditDialog',state='detached')
            page.evaluate('window.__holdLora=true')
            page.locator('[data-lora-edit="fixture-3"]').click()
            page.locator('#loraEditDelete').click()
            page.wait_for_selector('#loraConfirmDialog')
            page.locator('#loraConfirmSave').click()
            page.wait_for_selector('#loraConfirmDialog',state='detached')
            page.wait_for_selector('#loraEditDialog',state='detached')
            check('LoRA confirmed deletion closes both dialogs before syncing',page.evaluate('__heldLora.length===1') and page.locator('#createLoraCategory').is_enabled())
            page.locator('[data-lora-edit="fixture-4"]').click()
            page.locator('#loraEditNotes').fill('删除时打开的新内容')
            page.evaluate('()=>{window.__holdLora=false;window.__heldLora.shift()()}')
            page.wait_for_function('() => !window.__largeLora.some(x=>x.id==="fixture-3")')
            check('LoRA previous deletion cannot close another editor',page.locator('#loraEditNotes').input_value()=='删除时打开的新内容')
            page.locator('#loraEditCancel').click()
            page.wait_for_selector('#loraEditDialog',state='detached')
            check('LoRA background sync does not show the global progress dialog',page.locator('#dependencyProgress').is_hidden())
            check('LoRA leaves old draft storage untouched',page.evaluate('JSON.parse(localStorage.getItem(__oldLoraDraftKey)).values.name')=='旧草稿不能恢复')
            page.locator('[data-lora-edit="fixture-5"]').click()
            page.locator('#loraEditNotes').fill('只能写入第五条')
            page.evaluate('window.__failLoraNext=true')
            page.locator('#loraEditSave').click()
            page.wait_for_function('() => document.querySelector("#loraEditStatus")?.textContent.includes("隔离测试版本变化")')
            page.locator('#loraRelinkOpen').click()
            relink_target=page.locator('#loraRelinkResults button').filter(has_text='fixture-6.safetensors')
            relink_target.wait_for()
            page.evaluate('window.__holdLoraRead=true;window.__heldLoraReads=[]')
            page.locator('#loraEditSave').click()
            page.wait_for_function('() => __heldLoraReads.length===1')
            check('LoRA retry locks relink selection and search while reading the revision',relink_target.is_disabled() and page.locator('#loraRelinkSearch').is_disabled() and page.locator('#loraRelinkCancel').is_disabled())
            relink_target.evaluate('button=>button.click()')
            page.evaluate('()=>{window.__holdLoraRead=false;window.__heldLoraReads.shift()()}')
            page.wait_for_selector('#loraEditDialog',state='detached')
            page.wait_for_function('() => __largeLora.find(item=>item.id==="fixture-5").notes==="只能写入第五条"')
            check('LoRA retry cannot write the edits to another relink candidate',page.evaluate('__largeLora.find(item=>item.id==="fixture-6").notes')=='')
            check('LoRA does not create new local drafts after failure and retry',page.evaluate('Object.keys(localStorage).filter(key=>key.startsWith("chuangjie-launcher-lora-draft:")).length')==1)
            page.emulate_media(reduced_motion='no-preference')
            sample_script='''async()=>{
              const intervals=[],longTasks=[];let active=true,previous=performance.now();
              const observer=new PerformanceObserver(list=>longTasks.push(...list.getEntries().map(e=>({start:e.startTime,duration:e.duration}))));observer.observe({type:'longtask'});
              const frame=t=>{intervals.push(t-previous);previous=t;if(active)requestAnimationFrame(frame)};requestAnimationFrame(frame);
              const start=performance.now();for(let i=0;i<20;i++){launcherUi.navigate(i%2?'settings':'home');await new Promise(r=>setTimeout(r,85))}
              await new Promise(r=>setTimeout(r,350));active=false;observer.disconnect();const sorted=intervals.slice(1).sort((a,b)=>a-b);
              return {syntheticHost:true,nativeWindowsDpi:false,viewport:[innerWidth,innerHeight],dpr:devicePixelRatio,switches:20,spacingMs:85,elapsedMs:performance.now()-start,frames:sorted.length,p50Ms:sorted[Math.floor(sorted.length*.5)],p95Ms:sorted[Math.floor(sorted.length*.95)],maxMs:sorted.at(-1),intervalsOver25Ms:sorted.filter(x=>x>25).length,longTasks};
            }'''
            REPORT['performance']['reactSynthetic']=page.evaluate(sample_script)
            legacy=context.new_page()
            def serve_legacy(route):
                name=route.request.url.split('/__legacy/',1)[-1].split('?',1)[0]
                asset=SOURCE/'ChuangJie.Launcher.App/ui'/name
                if '/' in name or '\\' in name or not asset.is_file():route.abort();return
                route.fulfill(path=str(asset))
            legacy.route(BASE+'__legacy/**',serve_legacy)
            legacy.goto(BASE+'__legacy/index.html');legacy.wait_for_selector('#homeStart')
            REPORT['performance']['legacySynthetic']=legacy.evaluate(sample_script)
            REPORT['performance']['limitations']=['同机无界面 Chromium 和合成宿主，实际 Windows DPI、高刷新率和原生操作耗时另行验收。','rAF 间隔和长任务属于本次短采样，不能推断所有设备恒定帧率。']
            legacy.close()
            check('offline local assets',not REPORT['externalRequests'],REPORT['externalRequests'])
            check('no page errors',not REPORT['errors'],REPORT['errors'])
            check('no console errors',not REPORT['consoleErrors'],REPORT['consoleErrors'])
        finally:
            (OUT/'browser-verification.json').write_text(json.dumps(REPORT,ensure_ascii=False,indent=2),encoding='utf-8')
            context.close();browser.close()
    print(json.dumps({'passed':sum(c['passed'] for c in REPORT['checks']),'checks':len(REPORT['checks']),'report':str(OUT/'browser-verification.json')},ensure_ascii=False))

if __name__=='__main__':main()
