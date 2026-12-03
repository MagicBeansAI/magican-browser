# Outline "Magican" in OFL fonts the app already ships (Fredoka, Nunito, Outfit) via HarfBuzz shaping
# + fontTools instancing. Output: JSON with one SVG path (y-down, baseline 0, font units) per glyph.
import json, subprocess, sys
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.boundsPen import BoundsPen
FD='/Users/gouravd/Development/magicbeanbs100x/magician/'
FONTS={'fredoka':FD+'desktop/public/fonts/Fredoka.ttf','nunito':FD+'magios/Magios/Fonts/Nunito.ttf','outfit':FD+'desktop/public/fonts/Outfit.ttf'}
def run(key,text,axes,track=0):
    path=FONTS[key]
    var=','.join(f'{k}={v}' for k,v in axes.items())
    js=json.loads(subprocess.check_output(['hb-shape','--output-format=json','--variations='+var,path,text]))
    f=TTFont(path); inst=instancer.instantiateVariableFont(f,axes)
    gs=inst.getGlyphSet(); upm=inst['head'].unitsPerEm
    x=0; out=[]
    for g in js:
        name=g['g']; pen=SVGPathPen(gs)
        tp=TransformPen(pen,(1,0,0,-1,x+g['dx'],-g['dy'])); gs[name].draw(tp)
        bp=BoundsPen(gs); gs[name].draw(bp); b=bp.bounds
        out.append({'g':name,'x':x,'d':pen.getCommands(),'bounds':b,'adv':g['ax']})
        x+=g['ax']+track
    os2=inst['OS/2']
    return {'upm':upm,'width':x-track,'xh':os2.sxHeight,'cap':os2.sCapHeight,'asc':inst['hhea'].ascent,'desc':inst['hhea'].descent,'glyphs':out}
res={}
res['fredoka']=run('fredoka','magıcan',{'wght':600,'wdth':100},track=-6)
res['nunito']=run('nunito','Magican',{'wght':800},track=-4)
res['outfit']=run('outfit','Magican',{'wght':500},track=-8)
for k,v in res.items(): print(k,v['upm'],v['width'],v['xh'],v['cap'],[g['g'] for g in v['glyphs']])
json.dump(res,open(sys.argv[1],'w'))
