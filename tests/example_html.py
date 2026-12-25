"""Instrument a temporary copy of a demo, in the same script scope as its UI."""
def append_demo_script(folder, source):
    page = folder / 'index.html'
    html = page.read_text(encoding='utf-8')
    end = html.index('</script>', html.index('id="demo-js">'))
    page.write_text(html[:end] + '\n' + source + '\n' + html[end:], encoding='utf-8')
