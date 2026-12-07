from pathlib import Path
from PIL import Image, ImageDraw
p=Path(__file__).resolve().parents[1]/'resources'
p.mkdir(exist_ok=True)
im=Image.new('RGBA',(256,256));d=ImageDraw.Draw(im)
d.rounded_rectangle((4,4,252,252),radius=54,fill='#12243b')
d.rounded_rectangle((79,70,177,219),radius=24,fill='#5ee0c3')
d.rounded_rectangle((91,33,165,94),radius=9,fill='#dce8f6')
d.rectangle((106,45,116,69),fill='#12243b');d.rectangle((140,45,150,69),fill='#12243b')
d.ellipse((111,112,145,146),fill='#12243b');d.line((128,147,128,187),fill='#12243b',width=9)
d.polygon([(128,199),(112,179),(144,179)],fill='#12243b')
im.save(p/'app.ico',sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
