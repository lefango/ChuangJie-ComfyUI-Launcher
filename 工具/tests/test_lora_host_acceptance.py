"""Real invisible WebView2 -> production C# host -> installed ComfyUI service.

Run with the existing isolated host Python. Only owned, newly cloned fixtures
are writable. Never installs into the user's launcher or model directories.
"""
import argparse
import base64
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from types import SimpleNamespace

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('real_lora_acceptance', HERE / 'test_lora_integration.py')
real = importlib.util.module_from_spec(spec)
spec.loader.exec_module(real)
SOURCE = HERE.parents[1]
PROBE = SOURCE / '.runtime/bin/LoraHostProbe/Release/net10.0-windows/LoraHostProbe.dll'
EVIDENCE = SOURCE.parent / '文档/界面设计/2026-12-07-保留布局重设计/全面迁移验证/真实LoRA'


def step(name, script):
    return {'name': name, 'script': script}


def scenario(host, data, report, cover):
    profile = {'id': 'isolated-a', 'name': '真实隔离资料库', 'rootPath': str(host.root.parent),
               'comfyPath': str(host.root), 'pythonPath': sys.executable,
               'launch': {'host': '127.0.0.1', 'port': host.port, 'extraArguments': host.arguments}}
    steps = [
        step('real_library_and_host_identity', """
launcherUi.navigate('model-lora');await wait(()=>!$('#createLoraCategory').disabled);
window.initial=await library();check(initial.items.length>=3,'real fixture files missing');
window.req=async(op,body,more={})=>{try{return await launcherLora.request(op,{body,confirmed:true,...more})}catch(e){return {ok:false,code:e.code,error:e.message}}};
window.raw=async(op,body,more={})=>{const d=await launcherLora.request('describe');const requestId='probe-'+crypto.randomUUID();chrome.webview.postMessage({command:'lora.request',payload:{requestId,environmentId:'isolated-a',operation:op,body,query:{},expectedIdentity:d.result,confirmed:true,...more}});await wait(()=>__responses.some(r=>r.requestId===requestId));return __responses.find(r=>r.requestId===requestId)};
return {items:initial.items,identity:__responses.find(r=>r.identity)?.identity};
"""),
        step('create_category_direct_save_with_real_cover', """
await click('#createLoraCategory');check($('#loraCategoryDelete').hidden,'delete visible on create');
await fill('#loraCategoryName','宿主分类');
const bytes=Uint8Array.from(atob(COVER),c=>c.charCodeAt(0));const dt=new DataTransfer();dt.items.add(new File([bytes],'cover.png',{type:'image/png'}));
$('#loraCoverInput').files=dt.files;$('#loraCoverInput').dispatchEvent(new Event('change',{bubbles:true}));
await wait(()=>!$('#loraCategoryForm button[type=submit]').disabled);
await click('#loraCategoryForm button[type=submit]');check(!opened('#loraConfirmDialog'),'creation opened second confirmation');
await wait(()=>!$('#loraCategoryDialog'));window.cat=(await library()).categories.find(c=>c.name==='宿主分类');
check(cat?.cover&&cat.revision>0,'category or cover not persisted');return cat;
""".replace('COVER', json.dumps(cover))),
        step('create_child_uses_current_parent', """
await click('#loraFilterCategories');await wait(()=>!!document.querySelector('[data-category-open="'+cat.id+'"]'));
await click('[data-category-open="'+cat.id+'"]');await click('#createLoraCategory');await fill('#loraCategoryName','宿主子分类');
await click('#loraCategoryForm button[type=submit]');await wait(()=>!$('#loraCategoryDialog'));
window.child=(await library()).categories.find(c=>c.name==='宿主子分类');check(child.parent===cat.id,'wrong parent');return child;
"""),
        step('delete_cancel_and_single_confirm', """
await launcherLora.refresh(true);await wait(()=>!!document.querySelector('[data-category-edit="'+child.id+'"]'));
await click('[data-category-edit="'+child.id+'"]');await fill('#loraCategoryName','取消后保留的草稿');
window.beforeDelete=__responses.filter(r=>r.result?.deleted_file||r.requestId?.startsWith('never')).length;
await click('#loraCategoryDelete');check(opened('#loraConfirmDialog'),'missing confirmation');await click('#loraConfirmCancel');
check(opened('#loraCategoryDialog')&&$('#loraCategoryName').value==='取消后保留的草稿','cancel lost editor');
check((await library()).categories.some(c=>c.id===child.id),'cancel deleted record');
await click('#loraCategoryDelete');await click('#loraConfirmSave');check(!opened('#loraConfirmDialog')||$('#loraConfirmSave').disabled,'duplicate submit enabled');
await wait(()=>!$('#loraCategoryDialog'));await wait(()=>!document.querySelector('[data-category-edit="'+child.id+'"]'));
check(!(await library()).categories.some(c=>c.id===child.id),'delete did not persist');return {deletedChild:child.id,automaticRefresh:true};
"""),
        step('nonempty_unknown_and_system_categories_refused', """
const rows=(await library()).categories;
for(const name of ['有模型','未知文件','未分类']){const c=rows.find(x=>x.name===name);check(c,'missing fixture '+name);const r=await req('delete-empty-category',{id:c.id,revision:c.revision});check(!r.ok,'unsafe category deleted '+name)}
return {refused:['model','unknown file','system uncategorized']};
"""),
        step('stale_revision_and_missing_confirmation_refused', """
let r=await req('delete-empty-category',{id:cat.id,revision:cat.revision+1});check(!r.ok&&r.code==='conflict','stale revision accepted');
r=await raw('delete-empty-category',{id:cat.id,revision:cat.revision},{confirmed:false});check(!r.ok,'unconfirmed delete accepted');
const describe=await launcherLora.request('describe');const wrong={...describe.result,libraryPath:describe.result.libraryPath+'-wrong'};
r=await raw('delete-empty-category',{id:cat.id,revision:cat.revision},{expectedIdentity:wrong});check(!r.ok,'wrong library accepted');
return {staleRevision:true,confirmation:true,identity:true};
"""),
        step('delete_empty_category_and_cover_automatically_refresh', """
await click('#loraFilterCategories');await launcherLora.refresh(true);await wait(()=>!!document.querySelector('[data-category-edit="'+cat.id+'"]'));
await click('[data-category-edit="'+cat.id+'"]');await click('#loraCategoryDelete');await click('#loraConfirmSave');
await wait(()=>!$('#loraCategoryDialog'));await wait(()=>!document.querySelector('[data-category-edit="'+cat.id+'"]'));
check(!(await library()).categories.some(c=>c.id===cat.id),'empty category persisted');return {automaticRefresh:true};
"""),
        step('real_lora_editor_uses_saved_path_and_deletes_owned_attachments', """
await click('#loraFilterAll');await launcherLora.refresh(true);
window.owned=(await library()).items.find(i=>i.name==='托管模型');check(owned,'owned weight missing');
await wait(()=>!!document.querySelector('[data-lora-edit="'+owned.file+'"]'));
await click('[data-lora-edit="'+owned.file+'"]');await fill('#loraEditName','未保存的新名字');await fill('#loraEditNotes','删除取消后保留的备注');
await click('#loraEditDelete');await click('#loraConfirmCancel');check($('#loraEditNotes').value==='删除取消后保留的备注','cancel lost notes');
check((await library()).items.some(i=>i.file===owned.file&&!i.missing),'cancel removed file');
await click('#loraEditDelete');await click('#loraConfirmSave');await wait(()=>!$('#loraEditDialog'));
await wait(()=>!document.querySelector('[data-lora-edit="'+owned.file+'"]'));
check(!(await library()).items.some(i=>i.file===owned.file&&!i.missing),'weight persisted');return {originalFile:owned.file,automaticRefresh:true};
"""),
        step('shared_directory_delete_preserves_other_files', """
const shared=(await library()).items.find(i=>i.file==='shared.safetensors');check(shared,'shared file missing');
const r=await req('delete-lora-file',{file:shared.file,revision:shared.revision||0});check(r.ok,'shared file delete failed: '+r.error);
const keep=(await library()).items.find(i=>i.file==='keep.safetensors');check(keep&&!keep.missing,'unrelated model deleted');return r.result;
"""),
        step('delete_failure_keeps_real_editor_draft_and_requires_review', """
await launcherLora.refresh(true);await wait(()=>!!document.querySelector('[data-lora-edit="keep.safetensors"]'));
await click('[data-lora-edit="keep.safetensors"]');await fill('#loraEditNotes','冲突时不丢失');
const r=await req('lora',{file:'keep.safetensors',name:'外部并发改名',revision:0,notes:'来自另一个界面',trigger:'',categories:[]});check(r.ok,r.error);
await click('#loraEditDelete');await click('#loraConfirmSave');await wait(()=>$('#loraEditStatus').textContent.includes('复核')||$('#loraEditStatus').textContent.includes('失败'));
check(opened('#loraEditDialog')&&$('#loraEditNotes').value==='冲突时不丢失','failure lost draft');check($('#loraEditDelete').disabled,'conflict did not require review');
await click('#loraEditCancel');return {draftPreserved:true,requiresReview:true};
"""),
        step('save_conflict_preserves_real_draft_without_retry', """
await wait(()=>!$('#loraEditDialog'));await launcherLora.refresh(true);
window.reviewBase=(await library()).items.find(i=>i.name==='复核模型');check(reviewBase,'review fixture missing');
await wait(()=>!!document.querySelector('[data-lora-edit="'+reviewBase.id+'"]'));
await click('[data-lora-edit="'+reviewBase.id+'"]');await fill('#loraEditNotes','保存冲突时保留我的备注');
const peer=await req('lora',{file:reviewBase.file,name:reviewBase.name,revision:reviewBase.revision,categories:reviewBase.categories,cover:reviewBase.cover,notes:'另一个真实客户端的备注',trigger:'外部更新的触发词',strength_model:reviewBase.strength_model,strength_clip:reviewBase.strength_clip});
check(peer.ok,peer.error);window.reviewPeer=peer.result;
const responsesBefore=__responses.length;await click('#loraEditSave');
check(!opened('#loraConfirmDialog'),'ordinary save opened a second confirmation');
await wait(()=>$('#loraEditSave').disabled&&$('#loraEditStatus').textContent.includes('复核'));
check(opened('#loraEditDialog')&&$('#loraEditNotes').value==='保存冲突时保留我的备注','save conflict lost draft');
check(__responses.slice(responsesBefore).some(r=>!r.ok&&(r.mode==='conflict'||String(r.code).toLowerCase()==='conflict')),'no actual host conflict');
let actual=(await library()).items.find(i=>i.id===reviewPeer.id);check(actual.notes==='另一个真实客户端的备注','conflicting save overwrote winner');
await new Promise(r=>setTimeout(r,400));actual=(await library()).items.find(i=>i.id===reviewPeer.id);
check(actual.revision===reviewPeer.revision&&actual.notes==='另一个真实客户端的备注','write retried automatically');
launcherUi.navigate('home');await wait(()=>!$('#loraEditDialog'));check(document.querySelectorAll('#loraSearch').length===1,'LoRA DOM duplicated');
launcherUi.navigate('model-lora');await wait(()=>opened('#loraEditDialog'));
check($('#loraEditNotes').value==='保存冲突时保留我的备注'&&$('#loraEditSave').disabled,'route switch lost uncertain draft');
return {realConflict:true,draftPreserved:true,noAutomaticRetry:true,hiddenPortalRemoved:true};
"""),
        step('read_latest_review_then_direct_save_real_data', """
await click('#loraEditLatest');await wait(()=>!!$('#loraEditReview')&&!$('#loraEditLatest').disabled);
check($('#loraLatestPanel').textContent.includes('另一个真实客户端的备注'),'latest panel does not show actual winner');
check($('#loraEditNotes').value==='保存冲突时保留我的备注','read replaced local draft');
check($('#loraEditSave').disabled,'read silently authorized save');
await click('#loraEditReview');check(!$('#loraEditSave').disabled,'explicit review did not unblock save');
check($('#loraEditTrigger').value==='外部更新的触发词','unchanged field did not adopt actual latest value');
await click('#loraEditSave');check(!opened('#loraConfirmDialog'),'reviewed normal save opened confirmation');
await wait(()=>!$('#loraEditDialog'));
window.reviewSaved=(await library()).items.find(i=>i.id===reviewPeer.id);
check(reviewSaved.notes==='保存冲突时保留我的备注'&&reviewSaved.trigger==='外部更新的触发词','reviewed save not persisted');
check(reviewSaved.revision===reviewPeer.revision+1,'wrong revision or duplicate write');
check(reviewSaved.strength_model===0.65&&reviewSaved.strength_clip===0.75,'dual strengths were lost');
return {readLatest:true,explicitReview:true,directSave:true,record:reviewSaved};
"""),
        step('real_host_environment_switch_isolates_library_and_drafts', """
launcherUi.navigate('environment');await library();await wait(()=>!$('#profileSelect').disabled,45000);await wait(()=>!!$('#profileSelect option[value="isolated-b"]'));
await fill('#profileSelect','isolated-b');
await wait(()=>$('#loraEnvironment').textContent.includes('第二隔离环境'),45000);
launcherUi.navigate('model-lora');await wait(()=>__responses.some(r=>r.environmentId==='isolated-b'&&r.ok&&r.result?.items));
const b=await library();check(b.items.length===1&&b.items[0].file==='original.safetensors','cross-environment leak');
return {isolatedLibrary:b.items,environmentB:true};
"""),
    ]
    second=host.suite.hosts[1]
    profile_b={**profile, 'id':'isolated-b','name':'第二隔离环境','rootPath':str(second.root.parent),'comfyPath':str(second.root),
               'launch':{'host':'127.0.0.1','port':second.port,'extraArguments':second.arguments}}
    return {'dataRoot': str(data), 'report': str(report),
            'settings': {'profiles': [profile,profile_b], 'activeProfileId': profile['id'], 'theme': 'Dark',
                         'autoUpdatePlugins': False, 'autoOpenBrowser': False}, 'steps': steps}


def run_probe(suite, host, phase, cover):
    run = suite.runtime / phase
    run.mkdir()
    (run / '.cj-lora-host-probe').write_text('owned isolated acceptance', encoding='utf-8')
    target = run / 'scenario.json'
    report=EVIDENCE / (phase + '-' + suite.runtime.name + '.json')
    target.write_text(json.dumps(scenario(host, run / 'data', report, cover), ensure_ascii=False), encoding='utf-8')
    log=EVIDENCE / (phase + '-' + suite.runtime.name + '.log')
    with log.open('w',encoding='utf-8') as output:
        proc = subprocess.run(['dotnet', str(PROBE), str(target)], stdout=output, stderr=subprocess.STDOUT,
                              timeout=600, creationflags=real.HIDDEN, env=real.ENV)
    print(log.read_text(encoding='utf-8',errors='replace'),flush=True)
    real.check(proc.returncode == 0, f'Probe failed: {report}; see {log}')
    return json.loads(report.read_text(encoding='utf-8'))


def seed(suite,online=False):
    suite.prepare()
    for host in suite.hosts:
        (host.root / '.cj-lora-host-fixture').write_text('owned isolated fixture',encoding='utf-8')
    a=suite.a
    weight=(a.root/'models/loras/original.safetensors').read_bytes()
    for file in ('shared.safetensors','keep.safetensors','review.safetensors'):
        (a.root/'models/loras'/file).write_bytes(weight)
    (a.root/'models/loras/shared.txt').write_text('shared attachment must remain',encoding='utf-8')
    (a.root/'models/loras/personal.txt').write_text('personal fixture must remain',encoding='utf-8')
    image=__import__('PIL.Image',fromlist=['Image']).new('RGB',(16,16),(40,120,180)); buffer=io.BytesIO();image.save(buffer,format='PNG')
    cover=base64.b64encode(buffer.getvalue()).decode('ascii')
    if online:
        for host in suite.hosts:host.start()
        identity=a.http(real.PREFIX+'/identity')
    else:
        identity=a.bridge('describe')
    def write(operation,body):
        if online:
            header=base64.b64encode(json.dumps(identity).encode('utf-8')).decode('ascii')
            return a.http(real.PREFIX+'/'+operation,body,extra_headers={'X-CJ-LoRA-Identity':header})
        return a.bridge(operation,body,expectedIdentity=identity)
    cat=write('category',{'id':'has-model','name':'有模型','scope':'lora','revision':0})
    write('category',{'id':'unknown','name':'未知文件','scope':'lora','revision':0})
    write('category',{'id':'system-name','name':'未分类','scope':'lora','revision':0})
    (a.root/'models/loras/未知文件/personal.txt').write_text('must remain',encoding='utf-8')
    owned=write('lora',{'file':'original.safetensors','name':'托管模型','revision':0,'categories':[cat['id']],
                           'notes':'真实备注','trigger':'real trigger'})
    suite.review_record=write('lora',{'file':'review.safetensors','name':'复核模型','revision':0,'categories':[],
                                    'notes':'复核前原备注','trigger':'复核前原触发词','strength_model':0.65,'strength_clip':0.75})
    folder=(a.root/'models/loras'/owned['file']).parent
    (folder/'user-attachment.txt').write_text('owned folder attachment',encoding='utf-8')
    suite.owned_folder=folder
    suite.keep_hash=real.snapshot(a.root/'models/loras')
    return cover


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run',action='store_true')
    parser.add_argument('--phase',choices=['offline','online'],default='offline')
    args=parser.parse_args()
    if not args.run:parser.print_help();return 0
    EVIDENCE.mkdir(parents=True,exist_ok=True)
    suite=real.Acceptance(SimpleNamespace(comfy=SOURCE/'.runtime/host/ComfyUI',evidence=EVIDENCE,
                                         official_plugin_driver=None,official_commit=None))
    try:
        cover=seed(suite,online=args.phase=='online')
        report=run_probe(suite,suite.a,args.phase,cover)
        a=suite.a
        real.check(not suite.owned_folder.exists(),'owned directory or attachments remain')
        real.check(not (a.root/'models/loras/shared.safetensors').exists(),'shared model remains')
        for file in ('personal.txt','shared.txt','未知文件/personal.txt'):
            path=a.root/'models/loras'/file
            real.check(path.is_file(),'unrelated fixture removed: '+file)
            real.check(real.snapshot(a.root/'models/loras')[file]==suite.keep_hash[file],'unrelated fixture changed: '+file)
        real.check(not (a.root/'models/loras/宿主分类').exists(),'empty category directory or cover remains')
        reviewed=next(r for r in report['records'] if r.get('name')=='read_latest_review_then_direct_save_real_data')['result']['value']['record']
        review_folder=(a.root/'models/loras'/reviewed['file']).parent
        real.check((review_folder/'备注.txt').read_text(encoding='utf-8')=='保存冲突时保留我的备注','reviewed notes sidecar not persisted')
        real.check((review_folder/'触发词.txt').read_text(encoding='utf-8')=='外部更新的触发词','merged trigger sidecar not persisted')
        model_hash=__import__('hashlib').sha256((a.root/'models/loras'/reviewed['file']).read_bytes()).hexdigest()
        real.check(model_hash==a.original_hash,'reviewed save changed model weight bytes')
        if args.phase=='online':
            peer=a.library(online=True)
            real.check(not any(c['name']=='宿主分类' for c in peer['categories']),'other HTTP client sees stale category')
            deleted=next(r for r in report['records'] if r.get('name')=='real_lora_editor_uses_saved_path_and_deletes_owned_attachments')['result']['value']['originalFile']
            real.check(not any(i['file'] in ('shared.safetensors',deleted) and not i.get('missing') for i in peer['items']),'other HTTP client sees deleted model')
            peer_review=next(i for i in peer['items'] if i['id']==reviewed['id'])
            real.check(peer_review['notes']==reviewed['notes'] and peer_review['trigger']==reviewed['trigger'] and peer_review['revision']==reviewed['revision'],'independent HTTP client sees stale reviewed save')
            suite.events.append({'independentHttpClientSeesHostDeletes':True})
        suite.cases.append({'name':'real_webview_host_'+args.phase,'status':'PASS','detail':{'reportSteps':len(report['records']),
                            'realFilesVerified':True,'ownedDirectoryRemoved':True,'sharedFilesPreserved':True}})
        print('PASS real filesystem boundary verification',flush=True)
        return 0
    except Exception:
        import traceback
        suite.cases.append({'name':'real_webview_host_'+args.phase,'status':'FAIL','detail':traceback.format_exc()})
        traceback.print_exc();return 1
    finally:
        for host in suite.hosts:host.stop()
        suite.write()
        path=EVIDENCE/('results-'+suite.runtime.name+'.json')
        result=json.loads(path.read_text(encoding='utf-8'))
        result['limitations']=['透明无激活 WebView2 真实宿主；未操作用户桌面。','真实 CPU 微型 LoRA 夹具；未进行 GPU 出图或 Classic/Nodes 2.0 画布人工验收。','其他客户端同步以独立 HTTP 请求核验，未操控另一个可见界面。']
        path.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')


if __name__=='__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    raise SystemExit(main())
