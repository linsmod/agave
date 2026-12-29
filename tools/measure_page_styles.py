#!/usr/bin/env python3
"""Diff one page's styles between headless Chrome and agave.

The page's elements come from a fixed selector list (SELS below - edit it for
the page at hand); for every match this reports the bounding rect plus a set of
computed properties, and prints only the properties whose values differ.

Chrome measures everything in one CDP run. Agave measures property-by-property
(one probe run per property): reading ~40 accessors on every element in a single
agave eval hits an engine bug where later getComputedStyle() instances start
returning undefined for every dynamic accessor (registered in issues/INDEX.md),
which silently turns into "all properties missing". One property per run is
stable and repeatable; the rects come from their own run.

Two further caveats:
  * run with AGB_COLOR_SCHEME matching Chrome's -- otherwise a
    prefers-color-scheme:dark page is compared across two themes. Chrome's
    headless default follows the OS, so the tool sets agave to dark too.
  * Chrome is launched with --hide-scrollbars while agave reserves the layout
    scrollbar (15px), so a long page shows a constant ~15px width delta on
    html/body - that is the harness, not a style gap.

Usage:
  python tools/measure_page_styles.py debug/mshell/settings.html
  python tools/measure_page_styles.py <page.html> --width 1100 --height 800
"""
import argparse
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROBE = os.path.join(ROOT, 'tools', 'chrome_probe.py')
AGAVE = os.path.join(ROOT, 'build-zig-native', 'agave_shell.exe')
MEASURE = os.path.join(ROOT, 'tools', 'measure_page_styles_all.js')
PROP_TPL = os.path.join(ROOT, 'tools', 'measure_page_styles_prop.js.tpl')

SELS = ['html', 'body', 'main', 'h1', 'form', 'input', 'input#q', 'p', 'p.hint',
        '.watermark', '.watermark svg', 'section', 'section:nth-of-type(1)',
        'h2', '.row', '.row > div', '.row > div > div', '.dd', '.dd-btn', '.dd-menu',
        '.dd-item', 'code', 'label.opt', 'input[type=radio]', 'input[type=range]',
        'textarea', 'button', 'a', 'table', 'thead th', 'tbody td', 'tbody tr']

PROPS = ['display', 'position', 'width', 'height',
         'marginTop', 'marginBottom', 'marginLeft', 'marginRight',
         'paddingTop', 'paddingBottom', 'paddingLeft', 'paddingRight',
         'borderTopWidth', 'borderLeftWidth', 'borderTopLeftRadius',
         'fontSize', 'lineHeight', 'fontWeight', 'letterSpacing', 'textTransform',
         'textAlign', 'color', 'backgroundColor', 'boxShadow', 'transform', 'opacity',
         'flexDirection', 'alignItems', 'justifyContent', 'gap',
         'maxWidth', 'minWidth', 'flexGrow', 'flexShrink', 'flexBasis',
         'filter', 'visibility', 'overflowX', 'wordBreak', 'whiteSpace']

RECT_JS = """(function () {
  var sels = %s;
  var items = [];
  for (var s = 0; s < sels.length; s++) {
    var els; try { els = document.querySelectorAll(sels[s]); } catch (e) { continue; }
    for (var i = 0; i < Math.min(els.length, 4); i++) {
      var r = els[i].getBoundingClientRect();
      items.push({ k: sels[s] + (els.length > 1 ? '#' + i : ''), r: [r.left, r.top, r.width, r.height] });
    }
  }
  var text = JSON.stringify({ items: items });
  var size = 700, parts = Math.ceil(text.length / size);
  for (var c = 0; c < parts; c++)
    console.log('MPART|' + c + '|' + parts + '|' + text.substr(c * size, size));
})();"""


def parse_parts(text, marker):
    chunks, parts = {}, 0
    for line in text.splitlines():
        m = re.search(re.escape(marker) + r'\|(\d+)\|(\d+)\|(.*)$', line)
        if not m:
            continue
        chunks[int(m.group(1))] = m.group(3)
        parts = int(m.group(2))
    if len(chunks) != parts or parts == 0:
        return None
    return json.loads(''.join(chunks[i] for i in range(parts)))


def chrome_measure(page, width, height, wait):
    url = 'file:///' + page.replace('\\', '/')
    cmd = [sys.executable, PROBE, '--url', url, '--js-file', MEASURE,
           '--width', str(width), '--height', str(height), '--wait', str(wait)]
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    text = (out.stdout or '') + (out.stderr or '')
    return parse_parts(text, 'RESULTCHUNK')


def agave_run(page, js, width, height, wait, timeout):
    import tempfile
    fd, eval_path = tempfile.mkstemp(prefix='agb-mshell-', suffix='.js')
    try:
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            f.write(js)
        url = 'file:///' + page.replace('\\', '/')
        env = dict(os.environ)
        env['AGB_COLOR_SCHEME'] = 'dark'
        cmd = [AGAVE, '--probe', url, '--eval-file', eval_path,
               '--wait', str(wait), '--settle', '100', '--timeout', str(timeout)]
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout / 1000 + 30,
                             env=env, cwd=os.path.dirname(AGAVE))
        return (out.stdout or '') + (out.stderr or '')
    finally:
        try:
            os.remove(eval_path)
        except OSError:
            pass


def agave_rects(page, width, height, wait, timeout):
    js = RECT_JS % json.dumps(SELS)
    text = agave_run(page, js, width, height, wait, timeout)
    got = parse_parts(text, 'MPART')
    return {it['k']: it['r'] for it in (got['items'] if got else [])}


def agave_props(page, width, height, wait, timeout):
    tpl = open(PROP_TPL, encoding='utf-8').read()

    def one(prop):
        js = tpl.replace('PROP_NAME', prop)
        text = agave_run(page, js, width, height, wait, timeout)
        got = parse_parts(text, 'MPART')
        return prop, {it['k']: it.get('v') for it in (got['items'] if got else [])}

    props = {}
    with ThreadPoolExecutor(max_workers=10) as ex:
        for prop, values in ex.map(one, PROPS):
            props[prop] = values
    return props


def num(v):
    try:
        return round(float(v), 1)
    except (TypeError, ValueError):
        return None


def norm(v):
    if not isinstance(v, str):
        return ('v', v)
    v = v.strip()
    n = num(v[:-2]) if v.endswith('px') else None
    if n is not None:
        return ('px', n)
    if v.startswith('rgba(') or v.startswith('rgb('):
        inner = v[v.index('(') + 1:-1]
        parts = [num(x) for x in inner.split(',')]
        if len(parts) == 4 and parts[3] in (0.0, 0, 1.0, 1):
            return ('color', tuple(parts[:3]))
        return ('color+alpha', tuple(parts))
    return ('s', v)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('page')
    ap.add_argument('--width', type=int, default=1100)
    ap.add_argument('--height', type=int, default=800)
    ap.add_argument('--wait', type=int, default=700)
    ap.add_argument('--timeout', type=int, default=30000)
    ap.add_argument('--json-out', default='')
    args = ap.parse_args()

    page = os.path.abspath(args.page)
    chrome = chrome_measure(page, args.width, args.height, max(args.wait, 1200))
    if not chrome:
        raise SystemExit('chrome measurement failed')

    rects = agave_rects(page, args.width, args.height, args.wait, args.timeout)
    props = agave_props(page, args.width, args.height, args.wait, args.timeout)

    cmap = {it['key']: it for it in chrome['items']}
    keys = [it['key'] for it in chrome['items']]
    diffs = []
    for key in keys:
        c = cmap[key]
        a = {'rect': rects.get(key)}
        for p in PROPS:
            a[p] = props[p].get(key)
        bad = []
        cr = [round(x, 1) for x in c['rect']] if c.get('rect') else None
        ar = [round(x, 1) for x in a['rect']] if a['rect'] else None
        if cr != ar:
            bad.append(('rect', cr, ar))
        for p in PROPS:
            if p not in c:
                continue
            if norm(c[p]) != norm(a[p]):
                bad.append((p, c[p], a[p]))
        if bad:
            diffs.append((key, c['tag'], c.get('id', ''), bad))

    if args.json_out:
        with open(args.json_out, 'w', encoding='utf-8') as f:
            json.dump({'chrome': cmap, 'agave_rects': rects, 'agave_props': props}, f)

    print('page: %s  (chrome %d items, agave rects %d)' % (page, len(keys), len(rects)))
    for key, tag, eid, bad in diffs:
        print('\n[%s] %s%s' % (key, tag, ('#' + eid) if eid else ''))
        for p, cv, av in bad:
            print('   %-20s chrome=%-30s agave=%s' % (p, cv, av))
    print('\n%d/%d elements differ' % (len(diffs), len(keys)))


if __name__ == '__main__':
    main()


