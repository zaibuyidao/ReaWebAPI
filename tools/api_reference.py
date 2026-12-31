"""Generate and verify the offline API reference used by all packages."""
import argparse
import hashlib
from html import escape
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.version import ROOT, source_version
from tools.native_registry import inventory

SDK_HEADER = ROOT / 'src/vendor/reaper-sdk/sdk/reaper_plugin_functions.h'
JSFX_RUNTIME = ROOT / 'src/runtime/jsfx_runtime.cpp'

NAME = 'reawebapihelp.html'
INSTALLED = 'ReaWebAPI/docs/' + NAME
TEMPLATES = ROOT / 'tools/api-reference'
DOCS = ('runtime-api-inventory', 'host-api', 'host-api.zh-CN', 'eel-backend-compatibility',
        'runtime-api', 'runtime-api.zh-CN', 'native-services', 'native-services.zh-CN',
        'file-export', 'file-export.zh-CN', 'realtime', 'realtime.zh-CN', 'eel-backend-compatibility.zh-CN',
        'jsfx-webui', 'jsfx-webui.zh-CN', 'development')
DATA_MARK = '<script type="application/json" id="reference-data">'


def revision_id():
    if os.environ.get('GITHUB_SHA'):
        return os.environ['GITHUB_SHA']
    if shutil.which('git'):
        result = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True, text=True)
        if result.returncode == 0:
            return result.stdout.strip()
    return 'local'


def rows(document):
    for line in document.splitlines():
        if line.startswith('|') and line.endswith('|'):
            yield [cell.strip().replace(r'\|', '|') for cell in re.split(r'(?<!\\)\|', line[1:-1])]


def plain(text):
    return re.sub(r'\[([^]]+)\]\([^)]+\)', r'\1', text).replace(chr(96), '')


def add_note(entry, note, language=None):
    note = plain(note).strip()
    if not note:
        return
    key = language or ('zh' if re.search(r'[\u3400-\u9fff]', note) else 'en')
    note = note.replace('；', '。') if key == 'zh' else note
    summary = entry.setdefault(key, note)
    if entry['kind'] != 'host' and note != summary:
        details = entry.setdefault('detail' + key.title(), [])
        if note not in details:
            details.append(note)


def hosts():
    source = (ROOT / 'src/plugin/plugin.cpp').read_text(encoding='utf-8')
    registered = re.findall(r'^\s*add_api\("(\w+)"', source, re.M)
    definitions = re.findall(r'^\s*add_api\("(\w+)"[^;]*?,\s*"([^"]+)"\s*\);', source, re.M)
    if [name for name, _ in definitions] != registered or not registered:
        raise ValueError('Unrecognized ReaScript registration')
    lua_types = {'int': 'integer', 'bool': 'boolean', 'bool*': 'boolean', 'const char*': 'string'}
    py_types = {'int': 'Int', 'bool': 'Boolean', 'bool*': 'Boolean', 'const char*': 'String'}
    for name, definition in definitions:
        returns, inputs, names, note, _ = definition.split(r'\0')
        params = list(zip(filter(None, names.split(',')), filter(None, inputs.split(',')), strict=True))
        c_args = ', '.join(f'{typ} {key}' for key, typ in params)
        lua_args, eel_args = [], []
        for key, typ in params:
            arg = key.removesuffix('Optional')
            optional = 'optional ' if arg != key else ''
            lua_args.append(f'{optional}{lua_types[typ]} {arg}')
            eel_args.append(optional + (f'"{arg}"' if typ == 'const char*' else f'{typ.rstrip("*")} {arg}'))
        eel_result = returns
        if returns == 'const char*':
            eel_args.insert(0, '#retval')
            eel_result = 'bool'
        py_args = ', '.join(f'{py_types[typ]} {key}' for key, typ in params)
        python = f'{py_types[returns]} {name}({py_args})'
        if any(typ == 'bool*' for _, typ in params):
            python = f'({py_types[returns]} retval, {py_args}) = {name}({", ".join(key for key, _ in params)})'
        signatures = [
            ('C', f'{returns} {name}({c_args})'),
            ('EEL2', f'{eel_result} {name}({", ".join(eel_args)})'),
            ('Lua', f'{lua_types[returns]} reaper.{name}({", ".join(lua_args)})'),
            ('Python', python)
        ]
        yield dict(id='host.' + name, name=name, group='host', kind='host', en=note,
                   signatures=[dict(label=label, text=text) for label, text in signatures])


def jsfx_service_names():
    # Include both the built-in dispatch branches and the methods delegated to the DSP.
    source = JSFX_RUNTIME.read_text(encoding='utf-8')
    body = source.partition('Json Runtime::jsfx_call(')[2].partition('\n}')[0]
    extensions = re.search(r'\bextensions\s*\{([^}]+)\}', body)
    if not extensions:
        raise ValueError('Unrecognized JSFX service dispatch')
    return (set(re.findall(r'\bmethod\s*(?:==|!=)\s*"(\w+)"', body)) |
            set(re.findall(r'"(\w+)"', extensions[1])))


def jsfx_methods(document):
    methods = {}
    sdk_table = False
    for cells in rows(document):
        if not cells[0].startswith(('---', chr(96))):
            sdk_table = cells[0].startswith('SDK')
        if not sdk_table or not cells[0].startswith(chr(96)):
            continue
        if len(cells) == 2:
            method = re.findall(r'\x60([\w.]+)\x60', cells[0])
            if method and method[-1] not in ('paramsChanged', 'visibilityChanged'):
                methods[method[-1]] = plain(cells[1])
        elif len(cells) == 3:
            match = re.match(r'\x60(\w+(?:/\w+)*)\x60', cells[1])
            if match:
                for method in match[1].split('/'):
                    methods[method] = plain(cells[2])
    return methods


def check_names(label, expected, actual):
    missing, extra = sorted(expected - actual), sorted(actual - expected)
    if missing or extra:
        raise ValueError(f'{label}: missing {missing}, unexpected {extra}')


def translations(filename, columns):
    result = {}
    for number, line in enumerate((TEMPLATES / filename).read_text(encoding='utf-8').splitlines(), 1):
        if not line or line.startswith('#'):
            continue
        name, *values = line.split('\t')
        if name in result or not name.strip() or len(values) != columns or not all(v.strip() for v in values):
            raise ValueError(f'{filename}:{number}: duplicate or incomplete translation for {name}')
        result[name] = values
    return result


def add_diagnostics(names):
    # Keep the offline guide usable without following the online documentation link.
    guide = names['Diagnostics']
    guide.update(
        detailEn=[
            'Off stops automatic logging, probes and diagnostic timing. Queued records can finish writing. '
            'Existing files remain, and explicit reaper.debug.log() calls can still print to the REAPER console.',
            'Basic (errors) is the default. It logs errors for all apps and the Runtime without periodic probes. '
            'Select Include warnings to log warnings too.',
            'Debug filters events, including errors, by Target and category. Open the app or FX editor and click Refresh. '
            'Select App for every instance of an app ID, Window # for one window or JSFX # for one FX instance. '
            'To capture startup, enter comma-separated app IDs before opening the app. Use reaper.app.getId() to find an ID.',
            'Select at least one category. WebView, JavaScript and Performance enable periodic probes for visible, ready pages. '
            'JSFX alone records FX events without probing. To log call durations, select Performance and the relevant API category.',
            'Choose Manual or 5, 15 or 30 minutes under Stop and click Apply. Timed captures return to Basic. '
            'For Manual, switch back to Basic or Off when finished. '
            'Window and FX targets last only for this session. Use Open log folder to review the capture.',
            'Read reaper.debug.getDiagnostics() on demand, even in Off. The call can probe browser capabilities on first use. '
            'It does not start continuous monitoring. For the FX binding alone, use JSFXConnection.getIdentity().'
        ],
        detailZh=[
            'Off 停止自动记录日志、探测和诊断计时。已排队的记录可以写完，已有文件会保留。'
            '主动调用 reaper.debug.log() 仍可向 REAPER 控制台输出。',
            '默认模式 Basic (errors) 记录所有 App 和 Runtime 的错误，不发送周期性探测。勾选 Include warnings 后也会记录警告。',
            'Debug 按目标和类别筛选事件，错误也在筛选范围内。打开 App 或 FX 编辑器，点击 Refresh 刷新列表。'
            '在 Target 中选择 App 可覆盖同一 App ID 的所有实例，Window # 指定一个窗口，JSFX # 指定一个 FX 实例。'
            '要捕获启动过程，可在打开 App 前填入用英文逗号分隔的 App ID。使用 reaper.app.getId() 查询 ID。',
            '至少选择一个类别。勾选 WebView、JavaScript 或 Performance 时，宿主会定期探测可见且就绪的页面。'
            '只选 JSFX 时仅记录 FX 事件，不发送探测。要记录调用耗时，请同时勾选 Performance 和对应的 API 类别。',
            '在 Stop 中选择 Manual 或 5、15、30 分钟，点击 Apply 生效。定时诊断到期后回到 Basic。'
            '选用 Manual 时，请在排查结束后手动切回 Basic 或 Off。'
            '窗口和 FX 实例目标只在本次会话中有效。点击 Open log folder 查看日志。',
            'Off 下仍可按需调用 reaper.debug.getDiagnostics()。首次调用可能检测浏览器能力，查询不会开启持续监测。'
            '仅需 FX 绑定信息时，请使用 JSFXConnection.getIdentity()。'
        ],
        examples={'js': 'const { bridgeHealth } = await reaper.debug.getDiagnostics();\n'
                        'console.log(bridgeHealth.categories, bridgeHealth.enabled, bridgeHealth.performance);'},
        related=[])
    snapshot = names['reaper.debug.getDiagnostics']
    snapshot.setdefault('detailEn', []).append(
        'Returns one snapshot even in Off. The first call may check WebGL2 and Worker support. '
        'For the current FX binding alone, use JSFXConnection.getIdentity().')
    snapshot.setdefault('detailZh', []).append(
        'Off 下仍可读取一次快照。首次调用可能检测 WebGL2 和 Worker 支持。仅需当前 FX 绑定信息时，请使用 JSFXConnection.getIdentity()。')
    names['ReaWeb_GetDiagnostics'].update(
        detailEn=['Available in Off. Requesting a snapshot does not enable automatic monitoring.'],
        detailZh=['Off 下仍可查询快照。查询不会开启自动监测。'],
        examples={'lua': 'local snapshot = reaper.ReaWeb_GetDiagnostics(windowId)'})
    names['ReaWebDiagnostics'].update(
        detailEn=['bridgeHealth.categories is the category mask for this window. enabled indicates periodic probes '
                  'and performance indicates timing. A matching category can be active without probes.'],
        detailZh=['bridgeHealth.categories 是当前窗口匹配的类别位掩码。enabled 表示是否启用周期探测，'
                  'performance 表示是否计时。类别匹配时也可能未启用探测。'])
    names['ReaWebRuntimeCapabilities'].update(
        detailEn=['jsfx.diagnosticPerformance controls JSFX SDK startup timing. Older hosts may omit this flag.'],
        detailZh=['jsfx.diagnosticPerformance 控制 JSFX SDK 的启动计时。旧版宿主可能不提供此字段。'])
    names['JSFXConnection.getIdentity']['examples'] = {'js': (
        'const host = await connectJSFX();\n'
        'if ((await host.getCapabilities()).features.identity) {\n'
        '  const { fxGuid, fxIndex, fxLocation } = await host.getIdentity();\n'
        '  console.log(fxGuid, fxIndex, fxLocation);\n'
        '}')}
    names['jsfx.getIdentity'].update(
        detailEn=['Pass the sessionId from jsfx.getCapabilities. The SDK supplies it automatically. '
                  'This call checks the current FX binding without reading parameters or collecting a diagnostic snapshot.'],
        detailZh=['传入 jsfx.getCapabilities 返回的 sessionId。SDK 会自动填入此字段。'
                  '调用只核验当前 FX 绑定，不读取参数或采集诊断快照。'])
    for name in ('reaper.debug.getDiagnostics', 'ReaWeb_GetDiagnostics', 'ReaWebDiagnostics', 'reaper.debug.getLogs',
                 'JSFXConnection.getIdentity', 'JSFXConnection.getDiagnostics', 'jsfx.getIdentity', 'JSFX Web UI SDK',
                 'ReaWebRuntimeCapabilities'):
        entry = names[name]
        entry.setdefault('related', []).append(guide['id'])
        guide['related'].append(entry['id'])
    for method, member in [('getIdentity', 'getIdentity'), ('getDiagnostics', 'getDiagnostics'),
                           ('getCapabilities', 'getCapabilities'), ('getEditorSize', 'editor.getSize'),
                           ('setEditorSize', 'editor.setSize')]:
        service, sdk = names['jsfx.' + method], names['JSFXConnection.' + member]
        service['related'].append(sdk['id'])
        sdk.setdefault('related', []).append(service['id'])
    names['JSFX Web UI SDK']['related'] += ['jsfx.connectJSFX', 'type.JSFXConnection']
    for method in ('log', 'warn', 'error', 'inspect'):
        names['reaper.debug.' + method]['related'] = ['guide.diagnostics', 'runtime.debug.getLogs']


def render(version, revision, *, sdk_header=SDK_HEADER):
    docs = {name: (ROOT / f'docs/{name}.md').read_text(encoding='utf-8') for name in DOCS}
    entries = json.loads(subprocess.check_output(['node', str(TEMPLATES / 'contract.mjs')], cwd=ROOT))
    entries.extend(hosts())
    for name, meta in inventory(sdk_header).items():
        access = ('write', '写入') if meta.get('write') else ('read', '读取')
        if 'writeWhen' in meta or any('writePrefix' in p for p in meta.get('parameters', [])):
            access = ('read access for queries and write', '查询时读取、修改时写入')
        surface = 'reaper.native.run'
        grant = meta.get('extraGrant', 0)
        extra_en = f' Additional host grant bit {grant}.' if grant else ''
        extra_zh = f' 还需宿主授权位 {grant}。' if grant else ''
        entries.append(dict(id='sdk.' + name, name=name, group='REAPER SDK', kind='sdk',
                            en=meta.get('exclusionDetail') or f'{surface}. Requires {access[0]} access and a host export.{extra_en}',
                            zh=meta.get('exclusionDetail') or f'{surface}。需要{access[1]}权限及宿主导出。{extra_zh}',
                            signatures=[dict(label='C++', text=meta['signature'].replace('(*REAPERAPI_FUNCNAME(' + name + '))', name))]))
    names = {e['name']: e for e in entries}
    for document in ('host-api', 'host-api.zh-CN', 'runtime-api-inventory', 'runtime-api', 'runtime-api.zh-CN',
                     'native-services', 'native-services.zh-CN', 'file-export', 'file-export.zh-CN'):
        for cells in rows(docs[document]):
            if len(cells) < 2:
                continue
            for token in re.findall(r'\x60([^\x60]+)\x60', cells[0]):
                key = token.partition('(')[0]
                if key.startswith('reaper.ReaWeb_'):
                    key = key.removeprefix('reaper.')
                if key.startswith('writer.'):
                    key = key.replace('writer.', 'ReaWebFileWriter.', 1)
                if key in names:
                    add_note(names[key], cells[-1])
        # Attach a paragraph only to the call it introduces. Cross-references in
        # the same paragraph can describe a different API.
        prose = re.sub(r'^\x60{3}[^\n]*\n.*?^\x60{3}[^\n]*', '', docs[document], flags=re.M | re.S)
        for paragraph in re.split(r'\n\s*\n', prose):
            match = re.match(r'\x60(reaper\.\w+\.\w+|ReaWeb_\w+|source\.\w+)(?=[(\x60])', paragraph)
            if not match:
                continue
            name = match[1]
            if name.startswith('source.') and document.startswith('runtime-api'):
                name = name.replace('source.', 'ReaWebAudioSource.', 1)
            if name in names:
                entry = names[name]
                if name.startswith('ReaWebAudioSource.'):
                    entry.setdefault('related', []).append('runtime.audio.openSource')
                key = 'detailZh' if document.endswith('.zh-CN') else 'detailEn'
                value = plain(' '.join(paragraph.splitlines())).replace('；', '。')
                notes = entry.setdefault(key, [])
                if value not in notes:
                    notes.append(value)
    for document in ('runtime-api', 'development', 'native-services', 'host-api', 'eel-backend-compatibility',
                     'realtime', 'file-export'):
        for lang, code in re.findall(r'^~~~(js|javascript|lua|eel)\s*\n(.*?)^~~~', docs[document].replace(chr(96)*3, '~~~'), re.M | re.S):
            if len(code) > 1400:
                continue
            for name in re.findall(r'\breaper\.(?:\w+\.\w+|ReaWeb_\w+)|\bReaWeb_\w+(?=\()', code):
                entry = names.get(name) or names.get(name.removeprefix('reaper.'))
                if entry:
                    entry.setdefault('examples', {}).setdefault(lang.replace('javascript', 'js'), code.strip())
    service_docs = {
        'runtime': {'getInfo': 'Extension version and service ABI.', 'getHostVersion': 'REAPER version string.',
                    'getProjectSummary': 'Project name, track count and play state.',
                    'getTransportSnapshot': 'Transport state, position, cursor and tempo. Requires an available host snapshot.'},
        'jsfx': {}
    }
    runtime = (ROOT / 'src/runtime/runtime.cpp').read_text(encoding='utf-8')
    builtins = set(re.findall(r'\boperation == "(\w+)"', runtime))
    if builtins != set(service_docs['runtime']):
        raise ValueError('Update the documented built-in runtime service methods')
    service_docs['jsfx'] = jsfx_methods(docs['jsfx-webui'])
    service_zh = {'jsfx': jsfx_methods(docs['jsfx-webui.zh-CN']), 'runtime': {
        'getInfo': '读取扩展版本和服务 ABI。', 'getHostVersion': '读取 REAPER 版本字符串。',
        'getProjectSummary': '读取工程名称、轨道数和播放状态。',
        'getTransportSnapshot': '读取走带状态、播放位置、光标和速度。需要可用的宿主快照。'}}
    # Editor sizing is described in prose outside the SDK / service tables.
    service_docs['jsfx'].update(
        getEditorSize='Pass sessionId to read {width, height, customized, revision} for this editor.',
        setEditorSize='Pass sessionId, activation, width and height. Both dimensions must be integers from 100 to 8192. '
                      'The size is saved and shared by editors for the same effect and entry page.')
    service_zh['jsfx'].update(
        getEditorSize='传入 sessionId，读取编辑器的 {width, height, customized, revision}。',
        setEditorSize='传入 sessionId、activation、width 和 height。宽高须为 100 至 8192 的整数。'
                      '设置会保存并应用于同一效果器、同一入口页面的所有编辑器。')
    expected_jsfx = jsfx_service_names()
    for lang, table in [('en', service_docs['jsfx']), ('zh', service_zh['jsfx'])]:
        check_names(f'JSFX services ({lang})', expected_jsfx, set(table))
        for method, description in table.items():
            if not description.strip():
                raise ValueError(f'Empty {lang} description for jsfx.{method}')
    for service, methods in service_docs.items():
        condition = ('Built-in runtime service.' if service == 'runtime' else
                     'Bound JSFX Hosted WebView. DSP features require support from the associated effect.')
        for method, note in methods.items():
            entry = dict(id=f'service.{service}.{method}', name=f'{service}.{method}', group='services',
                         kind='service', en=condition + ' ' + note, related=['type.ReaWebHostService'])
            prefix = '内置运行时服务。' if service == 'runtime' else '适用于已绑定的 JSFX WebView。DSP 功能需要关联效果器支持。'
            entry['zh'] = prefix + service_zh[service][method]
            if service == 'runtime':
                entry['examples'] = {'js': f"await reaper.host.service('runtime').invoke('{method}')"}
            entries.append(entry)
    host_notes = {
        'GrantNative': '为规范的本地 HTML 入口覆盖默认 Native 权限。读取、写入和执行位分别为 1、2、4。传 0 禁用，传 32767 恢复默认权限。设置在 REAPER 退出时失效。',
        'Open': '打开本地 HTML，相对路径以 REAPER 资源目录的 Scripts 为基准。成功返回窗口 ID，失败返回 0。',
        'OpenEx': '用 JSON 设置实例键、窗口层级、外观、鼠标、键盘、跨域隔离和视频高刷新率。复用已有窗口时保留其配置。成功返回窗口 ID，失败返回 0。',
        'OpenDev': '打开明确受信任的本机回环 HTTP 开发页面，失败返回 0。',
        'Close': '关闭指定 ID 的 ReaWebAPI 窗口。',
        'Show': '显示窗口并保留当前焦点。窗口 ID 无效或已关闭时返回 false。',
        'IsOpen': '窗口仍然打开或正在初始化时返回 true。',
        'IsReady': '当前页面与宿主完成协议握手后返回 true。',
        'Focus': '激活浮动窗口或相应的 Docker 标签页，并将焦点交给 WebView。',
        'DevTools': '请求打开原生开发者工具。当前平台无法控制检查器时返回 false。',
        'SetShortcutRouting': '传入 true 将非编辑状态下的键盘输入交给 REAPER 主区快捷键。默认关闭，返回实际启用状态。关闭成功和出错都返回 false。',
        'SetMouseMode': '将鼠标策略设为 normal、passthrough 或 regions。失败返回 false，原因可通过 ReaWeb_GetLastError 查询。',
        'SetMouseRegions': '用 JSON 矩形数组替换鼠标交互区域，坐标以视口 CSS 像素为单位。失败返回 false。',
        'SetDocked': '停靠窗口或恢复浮动，返回操作后的停靠状态。成功取消停靠时也返回 false。',
        'IsDocked': '指定窗口位于 REAPER Docker 内时返回 true。',
        'Send': '将 UTF-8 文本加入已就绪页面的消息队列。成功入队返回 true。每条消息上限 1 MiB，不能包含 NUL。',
        'Receive': '非阻塞读取下一条来自 WebView 的消息。队列为空或出错时返回空字符串。',
        'SetFrame': '替换下一帧的文本，连续写入只保留最新值。上限 1 MiB，不能包含 NUL。',
        'GetDiagnostics': '返回指定窗口的 JSON 诊断数据。发生错误时返回空 JSON 对象。',
        'GetLastError': '读取最近一次原生入口错误。异步初始化错误也会写入 REAPER 控制台。'
    }
    for suffix, description in host_notes.items():
        names['ReaWeb_' + suffix]['zh'] = description
    for label, page in [('Diagnostics', 'diagnostics'), ('JSFX Web UI SDK', 'jsfx-webui'), ('External Clients', 'external-clients'),
                        ('Native C/C++ SDK', 'native-services'), ('Native Streams', 'native-streams')]:
        entries.append(dict(id='guide.' + page, name=label, group='guides', kind='guide', guide=page))
    names = {e['name']: e for e in entries}
    # Reuse the complete association from the guides so offline examples stay in sync.
    examples = [re.search(r'```json\n(.*?)\n```', docs[guide], re.S)[1]
                for guide in ('jsfx-webui', 'jsfx-webui.zh-CN')]
    if json.loads(examples[0]) != json.loads(examples[1]):
        raise ValueError('JSFX association examples differ between guides')
    names['JSFX Web UI SDK'].update(
        examples={'JSON': examples[0]}, related=['type.JSFXWebUIAssociation'],
        detailEn=['Place this JSON beside the JSFX with the same basename. Only entry is required inside JSFX_WebUI. '
                  'Reload the page for dawKeyboard. Close and reopen all editor windows for this effect after changing '
                  'entry, crossOriginIsolation or videoHighRefreshRate.'],
        detailZh=['将同名 JSON 放在 JSFX 旁。JSFX_WebUI 内只需填写 entry。修改 dawKeyboard 后重新加载页面。'
                  '更改 entry、crossOriginIsolation 或 videoHighRefreshRate 后，关闭该效果的所有编辑器窗口再打开。'])
    add_diagnostics(names)
    for name, (en, zh) in translations('descriptions.tsv', 2).items():
        names[name].update(en=en, zh=zh)
    # These handles share the same observable lifecycle and immutable metadata.
    for prefix in ('ReaWebStream', 'ReaWebVideoSurface', 'ReaWebWorkerVideoStream', 'ReaWebRealtimeSubscription'):
        fields = {
            'closed': ('True after this handle has closed.', '此句柄关闭后为 true。'),
            'error': ('The error recorded on this handle, or null when none is recorded.', '此句柄记录的错误，无错误记录时为 null。'),
            'info': ('Read-only metadata supplied when this connection opens.', '打开连接时提供的只读元数据。'),
            'on': ('Registers the callback for the specified event. The returned function removes that listener.',
                   '注册指定事件的回调。调用返回的函数可移除此监听器。')
        }
        for field, (en, zh) in fields.items():
            if entry := names.get(prefix + '.' + field):
                entry.update(en=en, zh=zh)
    ids = {e['id'] for e in entries}
    if len(ids) != len(entries):
        raise ValueError('Duplicate API anchors')
    for e in entries:
        if e['kind'] == 'type':
            e.setdefault('related', []).extend(item['id'] for item in entries if item['id'].startswith(e['id'] + '.'))
            if e['name'] == 'JSFXWebUIAssociation':
                e['related'].append('guide.jsfx-webui')
            if e['name'] == 'ReaWebEvents':
                e['related'] += [item['id'] for item in entries if item['kind'] == 'event']
        text = json.dumps(e.get('signatures', e.get('definitions', [])))
        links = ['type.' + name for name in sorted(set(re.findall(r'\b(?:ReaWeb|JSFX)\w+', text)))]
        e.setdefault('related', []).extend(link for link in links if link in ids and link != e['id'])
        if e['id'] == 'runtime.host.service':
            e['related'] += [item['id'] for item in entries if item['group'] == 'services']
        e['related'] = list(dict.fromkeys(e['related']))
    entries.sort(key=lambda e: (e['group'], e['name'].casefold()))
    data = json.dumps(dict(version=version, revision=revision, entries=entries), ensure_ascii=False, separators=(',', ':'))
    template = (TEMPLATES / 'page.html').read_text(encoding='utf-8')
    page = render_html(template, entries, data, version, revision)
    verify_contents(page, entries)
    return page


def bilingual(en, zh):
    if en == zh:
        return en
    return f'<span class="en">{en}</span><span class="zh" lang="zh-CN">{zh}</span>'


def render_html(template, entries, data, version, revision):
    by_name = {e['name']: e['id'] for e in entries}
    by_id = {e['id']: e for e in entries}
    name_pattern = re.compile(r'(?<![\w.])(?:' + '|'.join(re.escape(n) for n in sorted(by_name, key=len, reverse=True))
                              + r')(?![\w.-])')
    uses = {}
    for entry in entries:
        for target in entry['related']:
            if target.startswith('type.') and not target.startswith(entry['id'] + '.'):
                uses.setdefault(target, []).append(entry['id'])

    comments_zh = {key: zh for key, (zh,) in translations('comments.zh-CN.tsv', 1).items()}
    guide_names = {'diagnostics': '诊断', 'external-clients': '外部客户端', 'native-services': '原生 C/C++ SDK',
                   'native-streams': '原生数据流', 'jsfx-webui': 'JSFX Web UI SDK'}

    def translate_comment(match):
        note = re.sub(r'\s*\n\s*\*?\s*', ' ', match[1]).strip()
        return '/** ' + comments_zh[note] + ' */'

    def display_name(entry):
        name = escape(entry['name'])
        return bilingual(name, guide_names[entry['guide']]) if entry.get('guide') else name

    def link(entry):
        return f'<a href="#{escape(entry["id"])}">{display_name(entry)}</a>'

    def linked(text, current, syntax=False):
        def literal(value):
            safe = escape(value)
            if syntax:
                safe = re.sub(r'\b(optional|integer|boolean|string|int|bool|Int|Boolean|String)\b', r'<i>\1</i>', safe)
            return safe

        parts, end = [], 0
        for m in name_pattern.finditer(text):
            target = by_name[m[0]]
            if target != current and target.startswith(('runtime.', 'host.', 'type.', 'jsfx.', 'service.')):
                parts += [literal(text[end:m.start()]), link(by_id[target])]
                end = m.end()
        return ''.join(parts) + literal(text[end:])

    def line(label, value, ident, translated=None):
        code = linked(value, ident, syntax=label in ('EEL2', 'Lua', 'Python'))
        if translated and translated != value:
            code = bilingual(code, linked(translated, ident))
        return (f'<div class="line" data-lang="{escape(label)}"><span>{escape(label)}:</span> <code>{code}</code>'
                '<button class="copy" data-copy="code" aria-label="Copy">⧉</button></div>')

    labels = {'events': ('Events', '事件'), 'services': ('Native services', '具名服务'),
              'members': ('Object members', '返回对象成员'), 'types': ('Types', '类型'),
              'host': ('Host API', '宿主 API'), 'guides': ('SDK guides', 'SDK 指南')}
    index, body = [], []
    groups = sorted({e['group'] for e in entries}, key=lambda g: (not g.startswith('reaper.'), g))
    for group in groups:
        items = [e for e in entries if e['group'] == group]
        title = bilingual(*labels[group]) if group in labels else escape(group)
        index.append(f'<section data-group="{escape(group)}"><h3>{title}</h3><div class="columns" style="--rows4:{(len(items)+3)//4};--rows2:{(len(items)+1)//2}">'
                     + ''.join(link(e) for e in items) + '</div></section>')
        body.append(f'<section><h2>{title}</h2>')
        for e in items:
            ident = e['id']
            body.append(f'<article id="{escape(ident)}"><h3>{display_name(e)}'
                        '<button class="copy" data-copy="link">#</button></h3>')
            sigs = e.get('signatures', [])
            for sig in sigs:
                body.append(line(sig.get('label', 'TypeScript' if e['kind'] == 'event' else 'JavaScript'),
                                 sig['text'], ident))
            for definition in e.get('definitions', []):
                translated = re.sub(r'/\*\*(.*?)\*/', translate_comment, definition, flags=re.S)
                body.append(line('TypeScript', definition, ident, translated))
            comments = [n for n in [e.get('note'), *(sig.get('note') for sig in sigs)] if n]
            for lang in ('en', 'zh'):
                notes = [e.get(lang), *(comments if lang == 'en' else [comments_zh[n] for n in comments]),
                         *e.get('detail' + lang.title(), [])]
                if not any(notes):
                    raise ValueError(f'Missing {lang} description for {ident}')
                if e['kind'] == 'host' and any('#retval' in sig['text'] for sig in sigs):
                    notes.append('EEL2 writes the returned string to its first argument, #retval.' if lang == 'en' else
                                 'EEL2 将返回字符串写入第一个参数 #retval。')
                if e['name'] == 'ReaWeb_Open':
                    notes.append('The C line shows the registered signature. Native callers can pass nullptr for the optional boolean. The Python binding returns a tuple with the window ID in its first element.' if lang == 'en'
                                 else 'C 行显示注册签名，原生调用可传入 nullptr 省略可选布尔参数。Python 绑定返回元组，第一个元素是窗口 ID。')
                for note in dict.fromkeys(n.strip() for n in notes if n and n.strip()):
                    body.append(f'<p class="{lang}" lang="{lang}">{linked(note, ident)}</p>')
            if e.get('guide'):
                rev = revision if re.fullmatch('[0-9a-f]{40}', revision) else 'main'
                base = f'https://github.com/zaibuyidao/ReaWebAPI/blob/{rev}/docs/{e["guide"]}'
                body.append('<p>' + bilingual(f'<a href="{base}.md">Online guide</a>',
                                              f'<a href="{base}.zh-CN.md">在线指南</a>') + '</p>')
            for label, example in e.get('examples', {}).items():
                translated = re.sub(r'(?m)(^|\s)(// |-- )([^\n]+)', lambda m: m[1] + m[2] +
                                    (m[3] if m[3] == '{path, bytes}' else comments_zh[m[3]]), example)
                body.append('<div class="example"><small>' + bilingual('Example', '示例') + ' · ' + escape(label)
                            + '</small><pre><code>' + bilingual(escape(example), escape(translated)) + '</code></pre>'
                            + '<button class="copy" data-copy="code">⧉</button></div>')
            for targets, caption in ((uses.get(ident, []), ('Used by', '使用此类型的条目')),
                                     (e['related'], ('See also', '相关条目'))):
                if targets:
                    body.append('<p class="related">' + bilingual(*caption) + ' · ' +
                                ', '.join(link(by_id[t]) for t in dict.fromkeys(targets)) + '</p>')
            body.append('</article>')
        body.append('</section>')
    regions = {'INDEX': ''.join(index), 'BODY': '\n'.join(body), 'VERSION': escape(version),
               'REVISION': escape(revision), 'DATA': data.replace('<', r'\u003c')}
    return re.sub(r'@@(\w+)@@', lambda m: regions[m[1]], template).encode('utf-8')


def checked(directory, version, revision):
    page = (directory / NAME).read_bytes()
    manifest = json.loads((directory / 'reference.json').read_bytes())
    expected = dict(version=version, revision=revision, sha256=hashlib.sha256(page).hexdigest())
    if not isinstance(manifest, dict) or manifest.keys() != expected.keys():
        raise ValueError('Invalid API reference manifest')
    for field, value in expected.items():
        if manifest[field] != value:
            raise ValueError(f'API reference {field} mismatch: expected {value}, got {manifest[field]}')
    verify_contents(page, validate_page(page, version, revision))
    return page


def verify_contents(page, entries):
    """Check generated and prebuilt Help alike, including on packaging hosts without Node."""
    for entry in entries:
        if (not isinstance(entry, dict) or not isinstance(entry.get('id'), str) or not entry['id']
                or not isinstance(entry.get('related'), list)
                or not all(isinstance(target, str) for target in entry['related'])):
            raise ValueError('Invalid Help entry or related links')
    ids = {e['id'] for e in entries}
    if len(ids) != len(entries):
        raise ValueError('Duplicate API anchors')
    check_names('JSFX service entries', {'service.jsfx.' + name for name in jsfx_service_names()},
                {key for key in ids if key.startswith('service.jsfx.')})
    declarations = (ROOT / 'runtime/jsfx-webui.d.mts').read_text(encoding='utf-8')
    required = {'guide.diagnostics', 'guide.jsfx-webui', 'type.JSFXConnection.getIdentity',
                'runtime.debug.getDiagnostics', 'host.ReaWeb_GetDiagnostics'}
    for kind, name in re.findall(r'^export (interface|type|function) (\w+)', declarations, re.M):
        required.add(('jsfx.' if kind == 'function' else 'type.') + name)
    if missing := required - ids:
        raise ValueError(f'Missing Help entries: {sorted(missing)}')

    # The template emits one index link and one article per entry. Check the actual
    # markup as well as the embedded data, including descriptions supplied by JSDoc.
    html = page.decode('utf-8').partition(DATA_MARK)[0]
    index = html.partition('<nav id="index">')[2].partition('</nav>')[0]
    links = re.findall(r'<a href="#([^"]+)"', index)
    articles = re.findall(r'<article id="([^"]+)">(.*?)</article>', html, re.S)
    if len(links) != len(ids) or set(links) != ids:
        raise ValueError('Help index must link to every entry exactly once')
    if len(articles) != len(ids) or {key for key, _ in articles} != ids:
        raise ValueError('Help must contain one article per entry')
    targets = {target for e in entries for target in e['related']}
    targets.update(re.findall(r'<a href="#([^"]+)"', html))
    if broken := targets - ids:
        raise ValueError(f'Broken Help links: {sorted(broken)}')
    for key, body in articles:
        for lang in ('en', 'zh'):
            notes = re.findall(f'<p class="{lang}" lang="{lang}">(.*?)</p>', body, re.S)
            text = re.sub('<[^>]+>', '', ' '.join(notes)).strip()
            if not text or bool(re.search(r'[\u3400-\u9fff]', text)) != (lang == 'zh'):
                raise ValueError(f'Missing or untranslated {lang} description for {key}')


def validate_page(page, version, revision):
    start = page.index(DATA_MARK.encode()) + len(DATA_MARK)
    data = json.loads(page[start:page.index(b'</script>', start)])
    if (not isinstance(data, dict) or (data.get('version'), data.get('revision')) != (version, revision)
            or not isinstance(data.get('entries'), list) or not data['entries']):
        raise ValueError('Incorrect embedded API reference metadata')
    return data['entries']


def write(path, content):
    if path.exists() and path.read_bytes() == content:
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        tmp.write(content)
    Path(tmp.name).replace(path)


def build(directory, version, revision, *, sdk_header=SDK_HEADER):
    inputs = [Path(__file__), sdk_header, JSFX_RUNTIME, ROOT / 'tools/native_registry.py', ROOT / 'tools/native_policy.py', ROOT / 'tools/native_config_fields.py', ROOT / 'tools/version.py', ROOT / 'CMakeLists.txt', ROOT / 'src/plugin/plugin.cpp', ROOT / 'src/runtime/runtime.cpp',
              ROOT / 'examples/templates/modern/package-lock.json', ROOT / 'runtime/reaper.js',
              ROOT / 'runtime/reaper.d.ts', ROOT / 'runtime/runtime-api.d.ts', ROOT / 'runtime/jsfx-webui.d.mts',
              *(TEMPLATES / name for name in ('page.html', 'contract.mjs', 'tsconfig.json', 'descriptions.tsv', 'comments.zh-CN.tsv')), *(ROOT / f'docs/{name}.md' for name in DOCS)]
    key = hashlib.sha256(json.dumps([version, revision]).encode())
    for path in inputs:
        if path.is_file():
            key.update(hashlib.sha256(path.read_bytes()).digest())
    stamp = directory / 'inputs.sha256'
    if stamp.exists() and stamp.read_text() == key.hexdigest():
        try:
            return checked(directory, version, revision)
        except (OSError, ValueError):
            pass
    page = render(version, revision, sdk_header=sdk_header)
    directory.mkdir(parents=True, exist_ok=True)
    write(directory / NAME, page)
    manifest = dict(version=version, revision=revision, sha256=hashlib.sha256(page).hexdigest())
    write(directory / 'reference.json', (json.dumps(manifest) + '\n').encode())
    write(stamp, key.hexdigest().encode())
    return page


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--revision', default=revision_id())
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    (checked if args.verify else build)(args.output, source_version(), args.revision)
