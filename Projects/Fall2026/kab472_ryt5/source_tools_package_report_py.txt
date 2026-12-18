"""Build sanitized source appendices and a self-contained course submission ZIP."""
from pathlib import Path
from html import escape
from html.parser import HTMLParser
from urllib.parse import urlsplit, unquote
import json
import re
import shutil
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT / 'report'
OUT = ROOT / 'build_report' / 'kab472_ryt5'

def page(title, body):
    return ('<!doctype html><html lang="en"><meta charset="utf-8">'
            '<meta name="viewport" content="width=device-width, initial-scale=1">'
            f'<title>{title} | Pico Sports</title><link rel="stylesheet" href="styles.css">'
            f'<main class="wrap"><p><a href="index.html">Back to report</a></p><h1>{title}</h1>{body}</main></html>')

def main():
    entries=[]
    allowed={'.c','.h','.pio','.py','.ps1','.cmake','.in'}
    sources=[]
    for folder in ('src','tools','tests','cmake'):
        sources.extend(p for p in (ROOT/folder).rglob('*') if p.is_file() and p.suffix in allowed
                       and '__pycache__' not in p.parts and p.name!='wifi_local.h')
    sources.extend(ROOT/p for p in ('CMakeLists.txt','pico_sdk_import.cmake'))
    for src in sorted(sources):
        relative=src.relative_to(ROOT).as_posix()
        name='source_'+re.sub(r'[^A-Za-z0-9_]','_',relative)+'.txt'
        text=src.read_text(encoding='utf-8-sig',errors='replace')
        # Publish a configurable direct-mode default, never local private credentials.
        if src.name=='wifi_config.h':
            text=re.sub(r'(#define SPORTS_WIFI_PASSWORD )"[^"]*"',r'\1"SET_YOUR_PASSWORD"',text)
        (REPORT/name).write_text(text,encoding='utf-8')
        entries.append(f'<details><summary>{escape(relative)}</summary><p><a href="{name}">Download listing</a></p><pre><code>{escape(text)}</code></pre></details>')
    (REPORT/'source_listings.html').write_text(page('Commented source',
        '<p>Snapshot of project code, excluding local credentials, audio binaries, SDK dependencies, and Git metadata. Original source paths are shown below. Text downloads retain comments and notices.</p>'+''.join(entries)),encoding='utf-8')
    checklist='''<p>Edit <code>report/index.html</code> and add assets to <code>report</code>, then rebuild the package.</p>
<h2>Completed</h2><ul>
<li>Required report sections, equations, development history, AI-use discussion, training workflow, and tuning explanations.</li>
<li>System, hardware, throw-lifecycle, and audio diagrams with editable XML.</li>
<li>Setup and controller photographs, team names, contributions, publication permissions, and demo video.</li>
<li>Final play-session results: all three games played; scoring worked; two-player bowling and turn switching tested.</li>
<li>Professor’s demo experience, no noticeable response delay, and battery-powered breadboard controller with taped components and wiring.</li>
<li>Proposal budget retained as the original estimate.</li></ul>
<h2>Remaining review</h2><ul>
<li>Review music/effect attribution and permitted use, including audio in the demo. Unverified rights remain noted in the report.</li>
<li>Check both members’ contributions and borrowed-code references for omissions.</li>
<li>The ground-station photograph includes an additional Pico 2. Its role is not established by the current source, which builds both game targets for Pico W. Confirm its role if a functional description is needed.</li>
<li>Check the rebuilt ZIP in a browser on Ruth’s computer: photographs, diagrams, navigation, source downloads, and YouTube playback. Test another browser or operating system if available.</li></ul>
<h2>Package and submit</h2><ol>
<li>Run <code>python3 tools/package_report.py</code> on macOS, or <code>&amp; ./.venv/Scripts/python.exe tools/package_report.py</code> on Windows.</li>
<li>Extract <code>build_report/kab472_ryt5.zip</code> and open <code>kab472_ryt5/index.html</code>. Preview through a local HTTP server to check the embedded YouTube player.</li>
<li>Check for one top-level <code>kab472_ryt5</code> folder, matching filename case, and no private credentials, hidden Git files, or video binaries.</li>
<li>Upload the newly rebuilt ZIP to the course’s Cornell Box submission link and confirm success.</li></ol>'''
    (REPORT/'completion_checklist.html').write_text(page('Completion checklist',checklist),encoding='utf-8')
    # Rebuild only our named output folder; leave unrelated workspace files alone.
    OUT.mkdir(parents=True,exist_ok=True)
    assets=[p for p in REPORT.iterdir() if p.is_file() and p.suffix.lower() in {'.html','.css','.js','.png','.jpg','.jpeg','.svg','.ttf','.txt','.json','.xml'} and p.name not in {'report_content.html','test_results.json','completion_checklist.html','demo_thumbnail.jpg'}]
    names={p.name for p in assets}
    for old in OUT.iterdir():
        if old.is_file() and old.name not in names:old.unlink()
    for p in assets:
        if not re.fullmatch(r'[A-Za-z0-9_]+\.[A-Za-z0-9]+',p.name):raise ValueError(f'Unsafe filename: {p.name}')
        shutil.copyfile(p,OUT/p.name)
    validate(OUT)
    archive=OUT.parent/'kab472_ryt5.zip'
    with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED) as z:
        for p in sorted(OUT.iterdir()):
            if p.is_file():z.write(p,'kab472_ryt5/'+p.name)
    print(f'Packaged {len(assets)} files: {archive} ({archive.stat().st_size:,} bytes)')

class Links(HTMLParser):
    def __init__(self):super().__init__();self.links=[];self.ids=set()
    def handle_starttag(self,tag,attrs):
        attrs=dict(attrs)
        if 'id' in attrs:
            if attrs['id'] in self.ids:raise ValueError('Duplicate ID: '+attrs['id'])
            self.ids.add(attrs['id'])
        for key in ('href','src'):
            if key in attrs:self.links.append(attrs[key])

def validate(folder):
    pages={}
    for p in folder.glob('*.html'):
        parser=Links();parser.feed(p.read_text(encoding='utf-8'));pages[p.name]=parser
    exact={p.name for p in folder.iterdir()}
    for filename,parser in pages.items():
        for link in parser.links:
            parts=urlsplit(link)
            if parts.scheme or parts.netloc:continue
            target=unquote(parts.path) or filename
            if target not in exact:raise ValueError(f'{filename}: missing/case-mismatched {link}')
            if parts.fragment and target in pages and parts.fragment not in pages[target].ids:
                raise ValueError(f'{filename}: missing anchor {link}')
    for css in folder.glob('*.css'):
        for link in re.findall(r'url\(["\']?([^\)"\']+)',css.read_text()):
            if link not in exact:raise ValueError('Missing CSS asset: '+link)
    for p in folder.iterdir():
        if p.name.startswith('.') or p.suffix.lower() in {'.mp4','.mov','.webm','.mp3','.adpcm'}:
            raise ValueError('Excluded submission asset: '+p.name)
    print('Validated local links, anchors, filename case, CSS assets, and excluded-file rules.')

if __name__=='__main__':main()
