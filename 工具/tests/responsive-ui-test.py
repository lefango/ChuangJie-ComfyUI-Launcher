"""Headless layout regression; fixtures do not verify host or filesystem actions."""
import argparse
import json
import os
from pathlib import Path
from playwright.sync_api import sync_playwright

UI = Path(__file__).resolve().parents[2] / 'ChuangJie.Launcher.App/ui'
ROUTES = ['home', 'versions', 'plugins', 'python', 'torch', 'packages', 'git',
          'materials', 'models', 'model-clip', 'model-vae', 'model-lora',
          'console', 'settings', 'advanced']
MEASURE = """() => {
 const rect = el => {const r=el.getBoundingClientRect();return {x:r.x,y:r.y,width:r.width,height:r.height,right:r.right,bottom:r.bottom}};
 const q=s=>rect(document.querySelector(s));
 const scroll=document.querySelector('.page-scroll');
 return {viewport:{width:innerWidth,height:innerHeight},page:q('.page.active'),
  scroll:q('.page-scroll'),clientWidth:scroll.clientWidth,
  banner:q('#page-home .banner'),dock:q('.home-dock'),start:q('#homeStart'),
  shortcut:q('.shortcut'),icon:q('.shortcut svg'),topButton:q('#startButton'),
  status:q('.statusbar'),overflow:document.documentElement.scrollWidth>innerWidth+1};
}"""

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--evidence', type=Path, required=True)
    args=parser.parse_args()
    args.evidence.mkdir(parents=True,exist_ok=True)
    report={'kind':'headless-layout-only','checks':[],'failures':[],'jsErrors':[],'samples':[]}
    def check(name,passed,detail=None):
        report['checks'].append({'name':name,'passed':bool(passed),'detail':detail})
        if not passed: report['failures'].append(name)
    near=lambda a,b: abs(a-b)<1
    with sync_playwright() as pw:
        cached=sorted((Path(os.environ['LOCALAPPDATA'])/'ms-playwright').glob('chromium_headless_shell-*/chrome-headless-shell-win64/chrome-headless-shell.exe'))
        browser=pw.chromium.launch(headless=True,**({'executable_path':str(cached[-1])} if cached else {}))
        for dpr in (1,2.4):
            context=browser.new_context(viewport={'width':1040,'height':800},device_scale_factor=dpr)
            context.add_init_script("window.chrome={webview:{postMessage:()=>{},addEventListener:()=>{}}}")
            page=context.new_page()
            page.on('pageerror',lambda error:report['jsErrors'].append(str(error)))
            page.goto(UI.as_uri()+'/index.html')
            page.wait_for_function('!!window.launcherUi')
            page.emulate_media(reduced_motion='reduce')
            for theme in ('gold','aurora','nebula'):
                page.evaluate('(t)=>launcherUi.setTheme(t)',theme)
                for width,height in ((390,844),(720,800),(1040,800),(1440,900),(1920,1080),(3840,2160),(1040,800)):
                    page.set_viewport_size({'width':width,'height':height})
                    page.evaluate("launcherUi.navigate('home')")
                    page.wait_for_timeout(35)
                    m=page.evaluate(MEASURE)
                    name=f'{theme}/{dpr}/{width}x{height}'
                    report['samples'].append({'name':name,**m})
                    available=m['clientWidth']- (24 if width<=720 else 44)
                    check(name+'/fluid-home',near(m['page']['width'],available),m)
                    check(name+'/fluid-banner',near(m['banner']['width'],available) and near(m['banner']['height'],112))
                    check(name+'/full-dock',near(m['dock']['width'],m['clientWidth']))
                    check(name+'/start-right',near(m['start']['right'],m['dock']['right']-(12 if width<=720 else 22)))
                    check(name+'/fixed-start',near(m['start']['width'],210) and near(m['start']['height'],58),m['start'])
                    check(name+'/fixed-shortcut',near(m['shortcut']['width'],148) and near(m['shortcut']['height'],48))
                    check(name+'/fixed-icon',near(m['icon']['width'],19) and near(m['icon']['height'],19))
                    check(name+'/footer-visible',near(m['status']['bottom'],height) and m['dock']['bottom']<=m['status']['y']+1)
                    check(name+'/no-window-overflow',not m['overflow'])
                    for route in ROUTES[1:]:
                        page.evaluate('(r)=>launcherUi.navigate(r)',route)
                        dimensions=page.locator('.page.active').evaluate('(el)=>({width:el.getBoundingClientRect().width,client:el.parentElement.clientWidth,padding:parseFloat(getComputedStyle(el.parentElement).paddingLeft)+parseFloat(getComputedStyle(el.parentElement).paddingRight)})')
                        check(name+'/fluid-'+route,near(dimensions['width'],dimensions['client']-dimensions['padding']),dimensions)
                    # CSS fixtures only: exercise fixed tracks and wrapping with enough items.
                    page.evaluate("""() => {launcherUi.navigate('models');const p=document.querySelector('#page-models');
                      p.innerHTML='<div class=\"lora-grid layout-fixture\">'+Array.from({length:30},(_,i)=>'<article class=\"lora-card\"><div class=\"lora-card-placeholder\">封面</div><div class=\"lora-card-copy\"><strong>布局夹具 '+i+'</strong><small>固定尺寸</small><button class=button>编辑</button></div></article>').join('')+'</div>';}""")
                    cards=page.locator('.layout-fixture .lora-card').evaluate_all('(els)=>els.map(el=>{const r=el.getBoundingClientRect();return {width:r.width,height:r.height,x:r.x,y:r.y}})')
                    columns=sum(near(c['y'],cards[0]['y']) for c in cards)
                    check(name+'/fixed-cards',all(near(c['width'],148) and near(c['height'],240) for c in cards))
                    check(name+'/adaptive-columns',columns==max(1,int((available+10)//158)),{'columns':columns,'available':available})
                    if dpr==1 and width in (390,1440,3840):
                        page.screenshot(path=str(args.evidence/f'{theme}-{width}-cards.png'))
                        page.evaluate("launcherUi.navigate('home')")
                        page.screenshot(path=str(args.evidence/f'{theme}-{width}-home.png'))
                    page.evaluate("document.querySelector('#page-models').replaceChildren()")
            context.close()
        browser.close()
    check('no-js-errors',not report['jsErrors'],report['jsErrors'])
    (args.evidence/'layout-results.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps({'checks':len(report['checks']),'failures':len(report['failures']),'firstFailures':report['failures'][:10]},ensure_ascii=False))
    return 1 if report['failures'] else 0

if __name__=='__main__':
    raise SystemExit(main())
