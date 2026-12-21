"""Build only the media-free desktop client. No demo fixture, encoder or network."""
from pathlib import Path
import sys

root = Path(__file__).resolve().parent


def read(name):
    return (root / name).read_text()


def desktop_css():
    """Expand the prototype's one level of nesting for older Ventura WebKit."""
    parent = '#ep-live .ep-app'
    inside = False
    output = []
    for line in read('studio.css').splitlines():
        rule = line.strip()
        if rule == parent + '{':
            inside = True
        elif inside and rule == '}':
            inside = False
        elif inside and rule.startswith('&'):
            selectors, body = rule.split('{', 1)
            output.append(','.join(parent + ' ' + s.strip().lstrip('&').strip()
                                   for s in selectors.split(',')) + '{' + body)
        elif inside:
            if '{' in rule:
                raise ValueError('Unsupported nested style ' + rule)
            output.append(parent + '{' + rule + '}')
        else:
            output.append(line)
    return '\n'.join(output)


js = '\n'.join(read(name) for name in (
    'common.js', 'native.js', 'galaxy.js', 'arrangement.js', 'controls.js', 'native_controls.js', 'wisdom.js', 'assistants.js', 'preview_check.js'))
assert all(key not in js for key in ('AudioContext', 'decodeAudioData', 'data:audio', 'session.json'))
view = read('studio.html').replace('Local demo', 'Local controls')
view = view.replace('<div class="ep-headtools">', """<div class="ep-headtools">
<button data-id="classic" title="Show Classic (⌘1)">Classic</button>
<button data-id="open" title="Open Project (⌘O)">Open</button>
<button data-id="save" title="Save (⌘S)">Save</button>
<button data-id="export" class="ep-wide" title="Export WAV (⇧⌘R)">Export</button>""")
view = view.replace('<span class="ep-badge">Local controls</span>', """<button data-id="assistant" aria-controls="providers" aria-expanded="false">Connect AI</button>""")
view = view.replace('<div class="ep-convo"', """<section hidden id="providers" data-id="providers" aria-label="AI connections">
<button data-id="claude">Connect to Claude</button>
<button data-id="gpt">Connect to GPT</button>
<button data-id="local" hidden>Disconnect · Use local controls</button>
<small role="status" data-id="connectStatus"></small>
<button data-id="login" hidden></button><button data-id="connectCancel" hidden>Cancel</button>
<button data-id="outside" title="Mix from another app">Use Easypants from chat ↗</button>
</section>
<button data-id="wisdom" title="Preferences, evidence and backups (⌥⌘3)" data-icon="orbit">Wisdom<small>On this Mac</small></button>
<div class="ep-convo" """)
view = view.replace('<div class="ep-suggest">', '<div hidden data-id="focusInfo"></div><div class="ep-suggest">')
view = view.replace('maxlength="180"','maxlength="1000"')
view = view.replace('Undo mix change','Undo last edit')
view = view.replace('114 BPM', '—').replace('Try “solo the bass”', 'Try “lower selected 2 dB”')
view = view.replace('<button data-id="take"', '''<div class="ep-group">
<button data-id="prev" title="Previous 32 beats">‹</button>
<button data-id="follow" title="Follow playhead">Follow</button>
<button data-id="next" title="Next 32 beats">›</button>
</div><button data-id="take"''')
view = view.replace('<div class="ep-main">', '''<div id="connection" role="status">Connecting to the native session…</div>
<div class="ep-main">''')
view += '<style>' + desktop_css() + '''
#ep-live .ep-song{max-width:calc(50% - 355px);white-space:nowrap;text-overflow:ellipsis;overflow:hidden}
#ep-live .ep-asidehead [data-id=assistant]{margin-left:auto;color:var(--blue);font-size:12px;border:1px solid #65ddff55;background:#16435b55;height:27px;padding:0 7px}
#ep-live #providers{display:grid;gap:7px}
#ep-live #providers button{border:1px solid #618eb969;color:#cef2ff;justify-content:flex-start}
#ep-live #providers button:hover{background:#173554}
#ep-live #providers small{color:#a6bedb;font-size:11px}
#ep-live #providers [data-id=login]{background:#184844}
#ep-live .ep-app aside{overflow:auto}
#ep-live .ep-app .ep-asidehead{white-space:nowrap}
#ep-live .ep-reply{white-space:pre-wrap}
#ep-live .ep-headtools [data-id=classic]{border:1px solid #6694c966;color:#bde9ff}
@container(max-width:1080px){#ep-live .ep-headtools .ep-wide{display:none}#ep-live .ep-headtools{gap:0}}
@container(max-width:940px){#ep-live .ep-app .ep-song{display:none}#ep-live .ep-app .ep-tabs{left:45%}}
#ep-live #connection{position:absolute;inset:60px 0 0;z-index:9;background:#041129;display:grid;place-content:center;color:#bce9ff}
#ep-live .ep-app input:disabled{opacity:.4;cursor:not-allowed}
#ep-live .ep-app [data-id=take][aria-pressed=true]{background:#193e56;color:var(--blue)}
#ep-live .ep-app .ep-time{min-width:84px}
#ep-live .ep-app .ep-planet span{white-space:nowrap}
#ep-live .ep-app .ep-group button{font-size:12px}
#ep-live .ep-app .ep-progress{min-width:46px}
#ep-live .ep-app .ep-device{flex:1}
#ep-live .ep-app .ep-transport{gap:13px}
#ep-live .ep-app [data-id=track]{appearance:none;padding-right:21px;line-height:22px;
 background:linear-gradient(45deg,transparent 50%,#99b5cf 50%) right 9px center/5px 5px no-repeat,
 linear-gradient(135deg,#99b5cf 50%,transparent 50%) right 4px center/5px 5px no-repeat}
#ep-live .ep-app [data-id=track]:hover{color:var(--tone)}
#ep-live .ep-edit input{background:#061025;color:#ebf5ff;padding:5px 8px;border:1px solid #394e76;border-radius:6px;width:104px;cursor:text}
#ep-live .ep-edit small{display:block;color:#a8c0db;font-size:11px;line-height:1.5;margin-block:6px}
#ep-live .ep-edit footer{display:flex;justify-content:flex-end;gap:6px}
#ep-live .ep-edit button[type=submit]{background:#164c61;color:#a6f9f4}
#ep-live .ep-review{right:auto;left:14px;top:64px;width:282px}
#ep-live .ep-app aside .ep-review{position:static;flex:none;width:100%;max-width:100%;padding:12px 10px;margin-top:auto;background:linear-gradient(125deg,#193455,#0d2438);box-shadow:none;border-color:#69edff55}
#ep-live .ep-app aside:has(.ep-review:not([hidden])) .ep-suggest{display:none}
#ep-live .ep-app .ep-review button{padding:0 7px;font-size:12px}
#ep-live .ep-review strong{display:block;overflow-wrap:anywhere;font-size:13px}
@container(max-width:935px){#ep-live .ep-app aside{padding:10px;gap:10px}#ep-live .ep-app .ep-review button{padding:0 4px}#ep-live .ep-app .ep-asidehead strong{font-size:12px}}
#ep-live .ep-review p{font-size:12px;color:#bcd9f7}
#ep-live .ep-review footer{display:flex;justify-content:space-between;gap:4px}
#ep-live .ep-review [data-action=keep]{background:#184844;color:#b6ffe3}
#ep-live .ep-review progress{width:106px;accent-color:#69edff}
#ep-live .ep-app .ep-welcome{padding:15px;border-radius:14px;background:radial-gradient(ellipse at top right,#20618d69,transparent 76%),#142947;border:1px solid #77bddb44;line-height:1.5;font-size:13px}
#ep-live .ep-welcome strong{display:block;font-size:17px;letter-spacing:-.4px;font-weight:600;overflow-wrap:anywhere}
#ep-live .ep-welcome p{color:#c9e1f6;margin:6px 0 14px}
#ep-live .ep-app .ep-welcome button{font-size:12px;border:1px solid #80bae659;padding:0 10px;height:30px}
#ep-live .ep-app .ep-welcome button.ep-primary{color:#0b1b30;background:#83edff;font-weight:600;margin-right:6px}
#ep-live .ep-app .ep-welcome button.ep-primary:hover{background:#c7faff}
#ep-live [data-id=focusInfo]{font-size:12px;color:#a1ecfc}
#ep-live .ep-app .ep-headtools button{padding-inline:8px}
#ep-live .ep-app .ep-convo{min-height:72px}
#ep-live .ep-app .ep-convo:has(.ep-msg) .ep-welcome p{display:none}
#ep-live .ep-app .ep-convo:has(.ep-msg) .ep-welcome strong{margin-bottom:8px}
#ep-live .ep-app .ep-reply{flex-shrink:0}
@container(max-width:1030px){#ep-live .ep-app .ep-song{display:none}#ep-live .ep-app .ep-tabs{left:43%}}
@container(max-width:900px){#ep-live .ep-app .ep-headtools button{padding-inline:5px}#ep-live .ep-app .ep-tabs{left:40%}#ep-live .ep-app .ep-tabs button{padding-inline:6px}#ep-live .ep-app .ep-welcome{padding:10px}#ep-live .ep-app .ep-welcome button{padding:0 6px}}
</style>'''
view += '<style>'+read('wisdom.css')+'</style>'
view += '''<script>
window.addEventListener('error',e=>{
 const b=document.getElementById('connection')
 b.hidden=false;b.textContent='Studio error · '+e.message
 window.webkit?.messageHandlers?.check?.postMessage('FAIL '+e.message+' at '+e.lineno)
})
;(()=>{'use strict';
''' + js + '\n})();\n</script>'
Path(sys.argv[1]).write_text(read('window.html').replace('<!--workspace-->', view))
