#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# v0.10 asynchronous network tests: MiniBrowser (headless, short timeouts) against tests/net/server.py.
#   bash tests/net/run.sh      needs: cc, python3 + Pillow, a free port (PORT, default 18081)
set -u
cd "$(dirname "$0")/../.."
PORT=${PORT:-18081}; D=$(mktemp -d); pass=0; fail=0
command -v timeout >/dev/null 2>&1 || timeout() { perl -e 'alarm shift; exec @ARGV' "$@"; }   # macOS has no timeout(1)
cc -std=gnu11 -O1 -DMB_FAST_TIMEOUTS -DMWE_LIB mwe.c browser/minibrowser.c browser/mb_tls.c browser/mb_shot.c -lpthread -o "$D/mb" || exit 1
python3 tests/net/server.py "$PORT" >/dev/null 2>&1 & SP=$!
trap 'kill $SP 2>/dev/null; rm -rf "$D"' EXIT
for _ in 1 2 3 4 5 6 7 8 9 10; do (exec 3<>/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && break; sleep 0.3; done
U=http://127.0.0.1:$PORT
t() { # t <label> <expected-substring-in-output> <args...>
  local label=$1 want=$2; shift 2
  local out; out=$(timeout 60 "$D/mb" "$@" 2>&1)
  if printf '%s' "$out" | grep -qF -- "$want"; then pass=$((pass+1)); echo "PASS  $label"; else fail=$((fail+1)); echo "FAIL  $label (wanted: $want)"; printf '%s\n' "$out" | head -5; fi
}
num() { printf '%s' "$1" | sed -n "s/.*$2=\([0-9-]*\).*/\1/p"; }
# 1. first render does not wait for slow resources; everything settles; the hanging image fails by timeout
out=$("$D/mb" $U/index.html $D/i.bmp 800 400 --trace 2>&1)
fr=$(num "$out" first-render); st=$(num "$out" settled)
[ "${fr:--1}" -ge 0 ] && [ "$fr" -lt 500 ] && { pass=$((pass+1)); echo "PASS  first render in ${fr}ms (css 1.5s, js 1s, images slower)"; } || { fail=$((fail+1)); echo "FAIL  first render ${fr}"; }
[ "${st:-0}" -gt 1400 ] && [ "$st" -lt 9000 ] && { pass=$((pass+1)); echo "PASS  settled after ${st}ms, hanging image timed out"; } || { fail=$((fail+1)); echo "FAIL  settled ${st}"; }
echo "$out" | grep -q "failed=1" && { pass=$((pass+1)); echo "PASS  exactly the hanging image failed"; } || { fail=$((fail+1)); echo "FAIL  failed count"; echo "$out" | grep trace; }
mt=$(num "$out" maxtick); [ "${mt:-999}" -lt 100 ] && { pass=$((pass+1)); echo "PASS  longest mb_tick ${mt}ms (UI never blocked)"; } || { fail=$((fail+1)); echo "FAIL  maxtick ${mt}"; }
python3 - "$D" "$U" <<'PY' || { echo "FAIL  staged rendering"; exit 1; }
import sys,subprocess
from PIL import Image
D=sys.argv[1]; U=sys.argv[2]
def shot(ms):
    subprocess.run([D+"/mb",U+"/index.html",D+"/e.bmp","800","300","--early",str(ms)],capture_output=True)
    return Image.open(D+"/e.bmp").convert("RGB")
a=shot(250); b=shot(2400)
ok=a.getpixel((5,60))==(255,255,255) and b.getpixel((5,60))==(238,238,255)
print(("PASS" if ok else "FAIL")+"  unstyled text first (%s), stylesheet applied later (%s)"%(a.getpixel((5,60)),b.getpixel((5,60))))
sys.exit(0 if ok else 1)
PY
[ $? -eq 0 ] && pass=$((pass+1)) || fail=$((fail+1))
t "script from a slow <script src> ran after css+js arrived" "title: net test" $U/index.html $D/o.bmp 800 400
t "redirect followed"                 "title: redirected" $U/redir1 $D/o.bmp 800 300
t "redirect loop stops at the limit"  "title: Too many redirects" $U/redir $D/o.bmp 800 300
t "chunked response"                  "title: chunked" $U/chunked $D/o.bmp 800 300
t "server that never answers times out" "title: Timed out" $U/hang $D/o.bmp 800 300
t "headers that never finish time out" "title: Timed out" $U/trickle $D/o.bmp 800 300
t "nothing listening -> clear error"   "title: Could not connect" http://127.0.0.1:1/ $D/o.bmp 800 300
t "fetch().then() and AbortController (aborted request cancelled)" "aborted:AbortError" $U/fetch.html $D/o.bmp 800 300 --trace
t "abort cancels the connection"       "cancelled=1" $U/fetch.html $D/o.bmp 800 300 --trace
t "await fetch() continues with the result" "await done 42" $U/await.html $D/o.bmp 800 300
t "navigating away cancels pending requests" "cancelled=" $U/index.html $D/o.bmp 800 300 --early 200 --goto $U/ok.html --trace
t "...and the new page is shown"       "title: redirected" $U/index.html $D/o.bmp 800 300 --early 200 --goto $U/redir1
# size limit: a page whose stylesheet is bigger than 256 KB
cat > "$D/big.html" <<HTML
<html><head><title>big</title><link rel=stylesheet href="$U/huge.css"></head><body>x</body></html>
HTML
t "stylesheet over the size limit is refused" "failed=1" "file://$D/big.html" $D/o.bmp 800 300 --trace
t "repeat visit is served from the cache (css, js, 2 images)" "cache-hits=4" $U/index.html $D/o.bmp 800 300 --trace --goto $U/index.html
out=$("$D/mb" $U/fetch.html $D/o.bmp 800 300 --goto $U/fetch.html 2>&1)
[ "$(printf '%s' "$out" | grep -c 'aborted:AbortError')" = 2 ] && { pass=$((pass+1)); echo "PASS  scripts still work on the second page of a session (v0.9 bug: stale AST arena)"; } || { fail=$((fail+1)); echo "FAIL  second scripted page"; printf '%s\n' "$out" | head -4; }
# forms (v0.11): focus, typing, caret editing, select, checkbox, GET and POST submission
t "form: type text (UTF-8), edit with Left, Enter submits GET" "echo GET q=hello+%ED%95%9C&c=yes&s=b" $U/form.html $D/o.bmp 700 300 --click 60 55 --type "hello 한" --press Enter
t "form: Backspace edits at the caret" "echo GET q=ac&" $U/form.html $D/o.bmp 700 300 --click 60 55 --type "abc" --press Left --press Backspace --press Enter
t "form: select cycles on click, submit button adds its name" "s=a&go=Go" $U/form.html $D/o.bmp 700 300 --click 60 55 --type "x" --click 230 55 --click 280 55
t "form: POST with textarea (newline as CRLF) and urlencoded content type" "t=hi+there%0D%0A%21&u=x+y | application/x-www-form-urlencoded" $U/form.html $D/o.bmp 700 300 --click 60 100 --type " there" --press Enter --type "!" --click 400 120
# await really suspends (v0.13): the page keeps running (timers fire, ticks stay short) while an awaited fetch is pending
out=$("$D/mb" $U/await_ui.html $D/o.bmp 600 300 --trace 2>&1)
printf '%s' "$out" | grep -q "main script returned" && printf '%s' "$out" | grep -q "awaited ok=1 ticks-during-wait=many" && { pass=$((pass+1)); echo "PASS  await fetch(): timers kept firing during the 1.2 s wait"; } || { fail=$((fail+1)); echo "FAIL  await did not suspend"; printf '%s\n' "$out" | head -4; }
mt=$(num "$out" maxtick); [ "${mt:-999}" -lt 100 ] && { pass=$((pass+1)); echo "PASS  longest mb_tick ${mt}ms while awaiting (UI not blocked)"; } || { fail=$((fail+1)); echo "FAIL  maxtick ${mt} during await"; }
# cookies (v0.11)
t "cookies: Set-Cookie stored and sent (Secure refused on http, bad Domain refused, HttpOnly sent)" "Cookie: sid=abc123; pref=dark; secret=hid; gone=1" $U/setck $D/o.bmp 400 200 --goto $U/ck
t "cookies: Path restricts where a cookie is sent" "gone=1; narrow=x" $U/setck $D/o.bmp 400 200 --goto $U/only/ck
t "cookies: Max-Age=0 deletes" "Cookie: sid=abc123; pref=dark; secret=hid" $U/setck $D/o.bmp 400 200 --goto $U/delck --goto $U/ck
t "cookies: document.cookie hides HttpOnly, scripts can set (not HttpOnly), fetch() sends them" "fetch saw Cookie: sid=abc123; pref=dark; secret=hid; gone=1; fromjs=7" $U/setck $D/o.bmp 400 200 --goto $U/jsck.html
# text selection and clipboard (v0.13): page text (drag, word, line, Ctrl+A, Shift+arrows) and fields (drag, Shift+Home, cut/paste)
cat > "$D/sel.html" <<HTML
<html><body style="margin:8px;font-size:18px"><h1>Selection test</h1>
<p>The quick brown fox jumps over the lazy dog. Second sentence continues on the same paragraph, long enough to wrap onto another line in a narrow window.</p>
<p>Another paragraph with <b>bold words</b> and a <a href="$U/ok.html">link text</a> inside.</p>
<input id=f value="hello field value" style="width:260px"><br><textarea style="width:260px;height:60px">line one
line two</textarea></body></html>
HTML
SEL="file://$D/sel.html"
t "select: drag over page text copies it" "clipboard: lection test\\nThe quick brown fox jumps o" $SEL $D/o.bmp 460 560 --drag 40 120 250 150 --press C-c --clip
t "select: double-click = word" "clipboard: Selection" $SEL $D/o.bmp 460 560 --dblclick 100 120 --press C-c --clip
t "select: triple-click = line" "clipboard: Selection test" $SEL $D/o.bmp 460 560 --tripleclick 100 120 --press C-c --clip
t "select: Ctrl+A copies all page text (wrapped lines, paragraphs)" "inside.\\n\\nline one\\nline two" $SEL $D/o.bmp 460 560 --press C-a --press C-c --clip
t "select: Shift+Right extends from the clicked caret" "clipboard: Selec" $SEL $D/o.bmp 460 560 --click 40 120 --press S-Right --press S-Right --press S-Right --press S-Right --press S-Right --press C-c --clip
t "select: Shift+Down" "clipboard: Selection test" $SEL $D/o.bmp 460 560 --click 40 120 --press S-Down --press C-c --clip
t "select: a link is not followed after a drag" "title: file" $SEL $D/o.bmp 460 560 --drag 200 275 330 275
t "field: drag selects inside the input" "clipboard: llo field val" $SEL $D/o.bmp 460 560 --drag 30 350 110 350 --press C-c --clip
t "field: Ctrl+A, typing replaces the selection" "clipboard: NEW" $SEL $D/o.bmp 460 560 --click 60 350 --press C-a --type NEW --press C-a --press C-c --clip
t "field: Shift+Home selects to the line start" "clipboard: hello field val" $SEL $D/o.bmp 460 560 --click 120 350 --press S-Home --press C-c --clip
t "field: cut then paste" "clipboard: PASTED" $SEL $D/o.bmp 460 560 --click 60 350 --press C-a --press C-x --setclip PASTED --press C-v --press C-a --press C-c --clip
t "field: double-click selects a word" "clipboard: hello" $SEL $D/o.bmp 460 560 --dblclick 40 350 --press C-c --clip
# word moves (v0.14): Ctrl+Left/Right
t "select: Ctrl+Shift+Right selects to the next word" "clipboard: Selection test" $SEL $D/o.bmp 460 560 --click 40 120 --press C-S-Right --press C-S-Right --press C-c --clip
t "select: Ctrl+Shift+Left goes back a word" "clipboard: Selection" $SEL $D/o.bmp 460 560 --click 40 120 --press C-S-Right --press C-S-Right --press C-S-Left --press C-c --clip
t "field: Ctrl+Shift+Right selects a word" "clipboard: hello field" $SEL $D/o.bmp 460 560 --click 30 350 --press Home --press C-S-Right --press C-S-Right --press C-c --clip
t "field: Ctrl+Right moves by word, Shift+Home selects back" "clipboard: hello " $SEL $D/o.bmp 460 560 --click 30 350 --press Home --press C-Right --press C-Right --press C-Left --press S-Home --press C-c --clip
# animated GIF / WebP playback (v0.14): the host tick switches frames; first frame red (300 ms), then green for a very long time
python3 - "$D" <<'PY'
import sys
from PIL import Image
d = sys.argv[1]
fr = [Image.new('RGB', (40, 40), c) for c in ((255, 0, 0), (0, 255, 0))]
fr[0].save(d + '/anim.gif', save_all=True, append_images=fr[1:], duration=[300, 600000], loop=0)
fr[0].save(d + '/anim.webp', save_all=True, append_images=fr[1:], duration=[300, 600000], lossless=True, loop=0)
for n in ('gif', 'webp'): open(d + '/anim_' + n + '.html', 'w').write('<html><body style="margin:0"><img src="anim.' + n + '"></body></html>')
PY
pix() { python3 -c "from PIL import Image;im=Image.open('$1').convert('RGB');print(im.getpixel((10,50)))"; }
for kind in gif webp; do
  "$D/mb" "file://$D/anim_$kind.html" $D/a1.bmp 100 100 --wait 60 >/dev/null 2>&1
  "$D/mb" "file://$D/anim_$kind.html" $D/a2.bmp 100 100 --wait 900 >/dev/null 2>&1
  p1=$(pix $D/a1.bmp); p2=$(pix $D/a2.bmp)
  if [ "$p1" = "(255, 0, 0)" ] && [ "$p2" = "(0, 255, 0)" ]; then pass=$((pass+1)); echo "PASS  animated $kind: first frame, later the next one ($p1 -> $p2)"; else fail=$((fail+1)); echo "FAIL  animated $kind: $p1 -> $p2"; fi
done
# requestAnimationFrame (v0.14): callbacks get a numeric frame time, run once per frame, cancelAnimationFrame works
cat > "$D/raf.html" <<'HTML'
<html><body><script>
var n=0;function f(t){n++;if(n<5&&typeof t==='number'&&t>0)requestAnimationFrame(f);else document.title='raf done '+n+' '+(typeof t);}
requestAnimationFrame(f);var c=requestAnimationFrame(function(){document.title='cancelled ran'});cancelAnimationFrame(c);
</script></body></html>
HTML
t "rAF: timestamp argument, 5 frames, cancel" "title: raf done 5 number" "file://$D/raf.html" $D/o.bmp 200 100 --wait 500
# CSS @keyframes / animation and transition (v0.14); negative delays start them half way, so the colours are deterministic (progress ~0.5)
cat > "$D/kf.html" <<'HTML'
<html><head><style>body{margin:0}
@keyframes mix{from{background-color:#ff0000}to{background-color:#0000ff}}
@keyframes fade{from{opacity:1}to{opacity:0}}
@keyframes slide{0%{transform:translateX(0px)}100%{transform:translateX(100px)}}
#a{width:50px;height:50px;animation:mix 10s linear -5s both}
#b{width:50px;height:50px;background:#000;animation:fade 10s linear -5s both}
#c{width:20px;height:20px;background:#0a0;animation:slide 10s linear -5s both}
#d{width:50px;height:50px;background:#f00;animation:mix 10s linear 1000s}
#e{width:50px;height:50px;background:#f00;animation:mix 10s linear 1000s backwards}
</style></head><body><div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div></body></html>
HTML
cat > "$D/tr.html" <<'HTML'
<html><head><style>body{margin:0}
#a{width:50px;height:50px;background:#f00;transition:background-color 10s linear -5s}
#a.on{background:#00f}
#b{width:50px;height:50px;background:#0a0;transition:width 10s linear -5s}
#b.on{width:150px}
#c{width:50px;height:50px;background:#f0f}
#c.on{background:#00f}
</style></head><body><div id=a></div><div id=b></div><div id=c></div>
<script>setTimeout(function(){var ids=['a','b','c'];for(var i=0;i<3;i++)document.getElementById(ids[i]).className='on';},50);</script></body></html>
HTML
"$D/mb" "file://$D/kf.html" $D/k.bmp 300 400 --wait 400 >/dev/null 2>&1
"$D/mb" "file://$D/tr.html" $D/r.bmp 300 300 --wait 500 >/dev/null 2>&1
python3 - "$D" <<'PY'
import sys
from PIL import Image
d=sys.argv[1]
def near(a,b,t=14): return all(abs(x-y)<=t for x,y in zip(a,b))
k=Image.open(d+'/k.bmp').convert('RGB'); r=Image.open(d+'/r.bmp').convert('RGB')
# rows: the page starts at y=44 (toolbar)
checks=[("keyframes: colour halfway red->blue",k.getpixel((10,70)),(127,0,127)),
        ("keyframes: opacity halfway (black on white)",k.getpixel((10,120)),(138,138,138)),
        ("keyframes: translateX moves the box (x=70 is inside after 54px)",k.getpixel((70,150)),(0,170,0)),
        ("keyframes: delayed animation changes nothing before it starts",k.getpixel((10,190)),(255,0,0)),
        ("keyframes: fill-mode backwards shows the first frame during the delay",k.getpixel((10,240)),(255,0,0)),
        ("transition: background-color starts at the old colour and runs",r.getpixel((10,70)),(127,0,127)),
        ("transition: width grows (inside x=90, outside x=130)",(r.getpixel((90,120))[1],r.getpixel((130,120))[1]),(170,255)),
        ("transition: without a transition rule the change is immediate",r.getpixel((10,170)),(0,0,255))]
ok=True
for name,got,want in checks:
    good=near(got,want,3 if name.startswith("keyframes: delayed") or "without" in name or "width" in name else 14)
    print(("PASS  " if good else "FAIL  ")+name, "" if good else (got,want)); ok&=good
open(d+'/anim_ok','w').write('1' if ok else '0')
PY
if [ "$(cat $D/anim_ok)" = 1 ]; then pass=$((pass+8)); else fail=$((fail+1)); fi
# 2D transforms (v0.14): clicks hit the transformed shape, not the layout box
cat > "$D/xh.html" <<'HTML'
<html><head><style>body{margin:0;height:200px}#r{position:absolute;left:20px;top:20px;width:80px;height:40px;background:#f00;transform:rotate(90deg)}</style></head>
<body><div id=r>XXXXXXXX</div><script>document.getElementById('r').addEventListener('click',function(){document.title='hit'});</script></body></html>
HTML
t "transform: click inside the rotated shape hits" "title: hit" "file://$D/xh.html" $D/o.bmp 200 200 --click 60 54
t "transform: click in the old layout box (outside the shape) misses" "title: file://" "file://$D/xh.html" $D/o.bmp 200 200 --click 95 84
cat > "$D/xs.html" <<'HTML'
<html><head><style>body{margin:0;height:200px}@keyframes spin{from{transform:rotate(0deg)}to{transform:rotate(90deg)}}
#a{position:absolute;left:20px;top:20px;width:80px;height:40px;background:#f00;animation:spin 10s linear -5s both}</style></head><body><div id=a></div></body></html>
HTML
"$D/mb" "file://$D/xs.html" $D/xs.bmp 200 200 --wait 300 >/dev/null 2>&1
python3 - "$D" <<'PY'
import sys
from PIL import Image
im=Image.open(sys.argv[1]+'/xs.bmp').convert('RGB')
# halfway = ~45deg about the centre (60,40), page starts at y=44 in the screenshot: the old box's lower left corner (22,58) is outside the turned box, (60,20) is inside
ok = im.getpixel((60,44+20))[0]>200 and im.getpixel((23,44+58))==(255,255,255)
open(sys.argv[1]+'/xs_ok','w').write('1' if ok else '0')
PY
if [ "$(cat $D/xs_ok)" = 1 ]; then pass=$((pass+1)); echo "PASS  keyframes: rotate() is animated"; else fail=$((fail+1)); echo "FAIL  keyframes: rotate() is animated"; fi
echo "net tests: $pass passed, $fail failed"; [ $fail -eq 0 ]
