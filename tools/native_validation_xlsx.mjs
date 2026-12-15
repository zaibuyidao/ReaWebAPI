// Excel export for generate_native_validation.py. The ledgers remain the source of truth.
import { createRequire } from 'node:module';
import { writeFile } from 'node:fs/promises';
import { homedir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const runtime = process.env.CODEX_NODE_RUNTIME ||
  join(homedir(), '.cache/codex-runtimes/codex-primary-runtime/dependencies/node');
const require = createRequire(import.meta.url);
let modulePath;
try {
  modulePath = require.resolve('@oai/artifact-tool', { paths: [runtime] });
} catch {
  console.error('Set CODEX_NODE_RUNTIME to the Node runtime containing @oai/artifact-tool or use --markdown-only.');
  process.exit(1);
}
const { Workbook, SpreadsheetFile } = await import(pathToFileURL(modulePath).href);
const font = { name: 'Helvetica Neue', size: 10, color: '#233B50' };

function sheet(book, name, title, widths, lastRow) {
  const tab = book.worksheets.add(name);
  tab.showGridLines = false;
  tab.getRange('A1').format.columnWidth = 2.83203125;
  const area = tab.getRangeByIndexes(1, 1, lastRow - 1, widths.length);
  area.format.font = font;
  area.format.verticalAlignment = 'center';
  widths.forEach((width, i) => { tab.getRangeByIndexes(1, i + 1, 1, 1).format.columnWidthPx = width; });
  tab.getRange('B2').values = [[title]];
  tab.getRange('B2').format.font = { ...font, size: 14, bold: true };
  tab.getRange('B2').format.rowHeight = 25;
  tab.getRangeByIndexes(1, 1, 1, widths.length).format.borders = { bottom: { style: 'thin', color: '#B7CDD9' } };
  tab.getRange('B3').values = [[name]];
  tab.getRange('B3').format.font = { ...font, italic: true };
  return tab;
}

function header(range, labels) {
  range.values = [labels];
  range.format.fill = '#F2F2F2';
  range.format.horizontalAlignment = 'center';
  range.format.font = { ...font, bold: true };
  range.format.rowHeight = 21;
}

function table(book, name, title, id, labels, widths, rows) {
  const tab = sheet(book, name, title, widths, rows.length + 5);
  const heading = tab.getRangeByIndexes(4, 1, 1, labels.length);
  heading.values = [labels];
  if (!rows.length) {
    header(heading, labels);
    return;
  }
  const cells = tab.getRangeByIndexes(5, 1, rows.length, labels.length);
  cells.values = rows;
  for (const [i, label] of labels.entries()) {
    if (['参数序号', '形参数', '段或参数', '输入样本', '输出样本', 'SDK 行号', '审查结论'].includes(label))
      tab.getRangeByIndexes(5, 1 + i, rows.length, 1).format.horizontalAlignment = 'center';
  }
  cells.format.wrapText = true;
  cells.format.rowHeight = 14;
  const list = tab.tables.add(tab.getRangeByIndexes(4, 1, rows.length + 1, labels.length), true, id);
  list.style = 'TableStyleLight1';
  list.showBandedRows = false;
  list.showFilterButton = true;
  header(heading, labels);
  tab.freezePanes.freezeRows(5);
  tab.freezePanes.freezeColumns(2);
  for (const [i, label] of labels.entries()) {
    if (!['审查结论', '状态', 'Windows', 'macOS', 'Linux', '参数复核'].includes(label)) continue;
    const col = tab.getRangeByIndexes(5, i + 1, rows.length, 1);
    for (const [value, color] of [['未对齐', '#FADAD2'], ['待证', '#FFF0D9'], ['缺验收条件', '#FFF0D9']]) {
      col.conditionalFormats.add('cellIs', {operator:'equal',formula:'"' + value + '"',format:{fill:color}});
    }
  }
  rows.forEach((row, i) => {
    const lines = row.map((v, j) => String(v ?? '').split('\n').reduce((sum, part) => {
      const pixels = [...part].reduce((n, ch) => n + (ch.charCodeAt(0) > 255 ? 14 : 7.5), 0);
      return sum + Math.max(1, Math.ceil(pixels / (widths[j] - 14)));
    }, 0));
    if (Math.max(...lines) > 1) tab.getRangeByIndexes(i + 5, 1, 1, 1).format.rowHeight = Math.min(399, 17 * Math.max(...lines));
  });
}

async function exportReport(data) {
  const book = Workbook.create();
  const title = `ReaWebAPI ${data.version} · ${data.platform}`;
  const summary = sheet(book, '总览', title + ' · SDK 参数与模式', [232, 122, 740], 57 + data.stats.length);
  summary.getRange('B5').values = [['REAPER ' + data.host]];
  summary.getRange('D5').values = [['SDK ' + data.sdk]];
  header(summary.getRange('B6:D6'), ['审查结论', 'API 数', '统计范围']);
  summary.getRange('B7:B9').values = data.counts.map(([label]) => [label]);
  summary.getRange('D7:D9').values = [
    ['仅在当前登记范围内确认完整。不同版本和平台的证据分开保留。'],
    ['至少一个参数或对象方法受限。具体原因和复验条件见「未结模式」。'],
    ['缺少完整参数、模式或路径证据。历史通过记录仍保留。'],
  ];
  summary.getRange('B10:B11').values = [['SDK API 总数'], ['未结 API 数']];
  summary.getRange('B10:D10').format.borders = { top: { style: 'thin', color: '#B7CDD9' } };
  header(summary.getRange('B13:D13'), ['明细', '记录数', '计数单位']);
  const detail = [
    ['未结模式', data.modes, '同一 API 可包含多条未结记录。'],
    ['参数明细', data.params, '按 SDK 顺序登记。样本数空白表示未登记，0 表示归档未检出对应样本。'],
    ['实测证据', data.history, '按 API 关联，含历史记录、源码复核及原结果。同一用例可关联多个 API。'],
  ];
  table(book, '三平台对照', title + ' · 同版 SDK 横向对照', 'Comparison',
    ['API', 'Windows', 'macOS', 'Linux', '形参数', 'SDK 行号', 'Windows 限制来源', 'macOS 限制来源', 'Linux 限制来源',
      'Windows 处理性质', 'macOS 处理性质', 'Linux 处理性质'],
    [310, 135, 135, 135, 109, 112, 249, 249, 249, 182, 176, 171], data.comparison);
  table(book, '处理清单', title + ' · 未对齐模式的处理任务', 'BridgeActions',
    ['API', '首要任务', '处理性质', '参数或模式', '关联参数', '处理依据与范围', '复验条件', '实现或来源'],
    [257, 128, 128, 282, 191, 391, 326, 336], data.tasks);
  table(book, 'SDK 与宿主', title + ' · 外部约定及宿主观察', 'ExternalEvidence',
    ['API', '限制来源', '处理性质', '模式或一致范围', '依据或对照路径', '用例或来源'],
    [262, 184, 143, 356, 425, 355], data.external);
  table(book, '未结模式', title + ' · 后续复核', 'OpenModes',
    ['API', '审查结论', '参数或模式', '关联参数', '复核依据与边界', '后续验收', '来源或路径', '限制来源', '处理性质'],
    [254, 111, 318, 303, 401, 360, 338, 249, 201], data.modes);
  table(book, '待证分支', title + ' · 待证 API 的复核目标', 'PendingBranches',
    ['API', '形参或返回', 'SDK 类型', '样本依据', '输入摘录', '显式回写摘录', '专项路径', '仅补未证范围', 'SDK 行号', '建议核对场景', 'SDK 说明摘录'],
    [253, 188, 178, 170, 240, 203, 273, 346, 110, 303, 435], data.pending);
  table(book, 'API 清单', title + ' · 参数和模式审查', 'ApiReviews',
    ['API', '审查结论', '参数或模式判定', '证据摘要', 'SDK C++ 签名', '桥接约定', '授权与分发', '实现定位',
      'SDK 行号', '原 API 结论', '形参数', '限制来源', 'C++ 对照', '处理性质'],
    [260, 111, 414, 492, 440, 448, 198, 258, 104, 132, 105, 249, 209, 136], data.index);
  table(book, '参数明细', title + ' · 参数顺序、类型和规则', 'Parameters',
    ['API', '参数序号', 'C++ 参数', 'SDK 类型', '方向', 'JS 输入或输出', '规则与实用边界', '参数复核',
      '关联未结模式', '输入样本', '输出样本', '样本来源', 'SDK 行号', '限制来源', '处理性质',
      '样本依据', '输入摘录', '显式回写摘录', '摘录来源路径', '待证分支'],
    [260, 110, 215, 186, 118, 325, 454, 150, 335, 115, 115, 438, 104, 249, 201, 175, 241, 226, 225, 350], data.params);
  table(book, 'SDK 约定', title + ' · SDK 头文件及桥接参数规则', 'SdkNotes',
    ['API', '段或参数', 'SDK 说明或桥接规则', 'SDK 头文件行'], [260, 150, 760, 147], data.notes);
  table(book, '实测证据', title + ' · 分 API 历史记录', 'Evidence',
    ['API', '用例', '执行路径', '原始结果', '观察方式或版本', '结果、参数或限制', '扩展 SHA-256 前缀', '限制来源', 'C++ 对照', '一致范围',
      '证据类别', '关联记录'],
    [260, 296, 182, 175, 330, 595, 201, 249, 209, 425, 148, 287], data.history);
  table(book, '对照与限制', title + ' · 同条件结果和剩余限制', 'Findings',
    ['API', '审查结论', '限制来源', '一致范围或未结模式', '对照路径或未结依据', '用例或来源'],
    [271, 129, 244, 450, 371, 330], data.findings);
  if (data.rows.length) {
    const labels = ['用例', '路径', '状态', '记录版本', '关联 API', '操作', '参数及模式', '证据',
      '宿主效果', '补充观察', '条件或适用范围', '记录号', '日志或来源', '插件 SHA-256 或前缀', '限制来源', 'C++ 对照', '一致范围',
      '原始状态', '桥接返回及回写', 'C++ SDK 记录', '版本适用范围', '后续处理', '证据类别'];
    const widths = [296, 153, 140, 155, 242, 233, 336, 417, 250, 340, 304, 242, 268, 294, 249, 209, 425,
      188, 280, 330, 208, 160, 142];
    table(book, '逐项用例', title + ' · 全部执行路径', 'Cases', labels, widths, data.rows);
    table(book, '宿主效果', title + ' · 桥接结论与宿主观察', 'Effects', labels, widths, data.effects);
    detail.push(['逐项用例', data.rows, '按证据记录计数。不同构建或结果分开登记，保留原生对照和历史尝试。']);
    header(summary.getRange('B22:D22'), ['专项记录', '条数', '判定范围']);
    summary.getRange('B23:B28').values = [['通过'], ['桥接对齐'], ['未对齐'], ['缺验收条件'], ['仅原生对照'], ['历史记录']];
    summary.getRange('D23:D28').values = [
      ['仅确认该记录的路径与场景。原生路径通过不能证明桥接通过。'],
      ['同条件下的结果一致。未见预期效果时单独记录。'],
      ['按专项记录统计。整项差异和首要任务见「处理清单」。'],
      ['缺少同条件观察、设备或有效场景。'],
      ['仅保留原生结果，桥接对照条件仍待补齐。'],
      ['含历史失败、受阻及修复前的记录。原始状态保留，不据此推算当前缺陷。'],
    ];
    summary.getRange('C23:C28').formulas = Array.from({length: 6}, (_, i) =>
      [`=COUNTIF('逐项用例'!$D$6:$D$${data.rows.length + 5},B${23+i})`]);
  }
  detail.push(['对照与限制', data.findings, '按对照范围或未结模式登记。结果一致可包括空返回、未写入或未观察到效果。']);
  const end = data.index.length + 5;
  summary.getRange('D11').values = [['未对齐项的首要任务见下方统计。具体适配范围见「处理清单」，原生结果见「SDK 与宿主」。']];
  header(summary.getRange('B39:D39'), ['未对齐项的处理性质', 'API 数', '每个 API 只按首要任务计入一类']);
  for (const [i, [label, , note]] of data.actions.entries()) {
    const row = 40 + i;
    summary.getRange('B' + row).values = [[label]];
    summary.getRange('C' + row).formulas = [[`=COUNTIFS('API 清单'!$C$6:$C${end},$B$8,'API 清单'!$O$6:$O${end},B${row})`]];
    summary.getRange('D' + row).values = [[note]];
  }
  summary.getRange('B46:D46').format.borders = { top: { style: 'thin', color: '#B7CDD9' } };
  summary.getRange('B46').values = [['未对齐合计']];
  summary.getRange('C46').formulas = [['=SUM(C40:C45)']];
  summary.getRange('D46').values = [['只统计未对齐的 API。待证项单独统计。桥接待修不代表已在本平台复现全部缺口。']];
  summary.getRange('B48:B49').values = [['处理清单明细'], ['SDK 与宿主记录']];
  summary.getRange('C48:C49').formulas = [
    [`=COUNTA('处理清单'!B6:B${Math.max(6, data.tasks.length + 5)})`],
    [`=COUNTA('SDK 与宿主'!B6:B${Math.max(6, data.external.length + 5)})`],
  ];
  summary.getRange('D48:D49').values = [
    ['按参数或模式拆分，同一接口可有多条任务，包含保留的保护措施。'],
    ['外部契约、平台约定、宿主行为和一致结果独立登记，不能按记录数推算缺陷数。'],
  ];
  summary.getRange('B39:D49').format.rowHeight = 14;
  summary.getRange('C40:C49').format.horizontalAlignment = 'center';
  summary.getRange('C40:C49').setNumberFormat('#,##0');
  header(summary.getRange('B51:D51'), ['未对齐项的外部来源', '涉及 API 数', '含已对齐的子项。计入来源不代表 SDK 或宿主存在缺陷。']);
  summary.getRange('B52:B55').values = data.overlap.map(([label]) => [label]);
  const restricted = `'API 清单'!$C$6:$C${end},$B$8`;
  const source = row => `'API 清单'!$M$6:$M${end},"*"&B${row}&"*"`;
  summary.getRange('C52:C55').formulas = [
    [`=COUNTIFS(${restricted},${source(52)})`],
    [`=COUNTIFS(${restricted},${source(53)})`],
    [`=COUNTIFS(${restricted},${source(52)},${source(53)})`],
    ['=C52+C53-C54'],
  ];
  summary.getRange('D52:D55').values = [
    ['公开约定不完整，可能只影响部分参数、回调或返回对象。'],
    ['有原生观察，包括两端结果一致的空返回或无可见效果。'],
    ['同一 API 同时有 SDK 和宿主记录，可以来自不同模式。'],
    ['按 API 名称去重。仍需等待外部契约的首要任务见上表。'],
  ];
  summary.getRange('B51:D55').format.rowHeight = 14;
  header(summary.getRange('B57:D57'), ['证据范围', '数量', '登记口径']);
  const notes = ['按记录计数，历史尝试不计入 API 判定。', '证据保留在「逐项用例」和「实测证据」。',
    '合并相同用例名称及路径，不合并直调和脚本。', '只收录明确标注的宿主观察。空白表示未单独登记。',
    '包含占位参数。输出只统计显式回写。', '归档未定位样本，仍保留原有用例结论。',
    '输入与回写按实参摘录，省略号表示仅展示部分取值。', '只列与待证范围有关的声明参数。',
    '无形参时核对返回值、宿主效果及适用的资源约定。'];
  summary.getRangeByIndexes(57, 1, data.stats.length, 3).values = data.stats.map(([k,n], i) => [k,n,notes[i]]);
  summary.getRange('B57:D66').format.rowHeight = 14;
  summary.getRange('C58:C66').format.horizontalAlignment = 'center';
  summary.getRange('C58:C66').setNumberFormat('#,##0');
  summary.getRange('C52:C55').format.horizontalAlignment = 'center';
  summary.getRange('C52:C55').setNumberFormat('#,##0');
  header(summary.getRange('B29:D29'), ['限制来源', '涉及 API 数', '按来源分别去重，同一 API 可有多种来源']);
  for (const [i, [label, , note]] of data.limits.entries()) {
    const row = 30 + i;
    summary.getRange('B' + row).values = [[label]];
    summary.getRange('C' + row).formulas = [[`=COUNTIF('API 清单'!$M$6:$M${end},"*"&B${row}&"*")`]];
    summary.getRange('D' + row).values = [[note]];
  }
  summary.getRange('B37').values = [['有 C++ 直调一致记录']];
  summary.getRange('C37').formulas = [[`=COUNTIF('API 清单'!$N$6:$N${end},"桥接对齐*")`]];
  summary.getRange('D37').values = [['按 API 去重。仅证明「对照与限制」中列明的范围，整项结论仍以「API 清单」为准。']];
  summary.getRange('B29:D37').format.rowHeight = 14;
  summary.getRange('C30:C37').format.horizontalAlignment = 'center';
  summary.getRange('C30:C37').setNumberFormat('#,##0');
  summary.getRange('C7:C9').formulas = data.counts.map((_, i) =>
    [`=COUNTIF('API 清单'!$C$6:$C$${end},B${i+7})`]);
  summary.getRange('C10:C11').formulas = [['=SUM(C7:C9)'], ['=C8+C9']];
  for (const [i, [name, rows, note]] of detail.entries()) {
    summary.getRange('B' + (14 + i)).values = [[name]];
    summary.getRange('C' + (14 + i)).formulas = [[`=COUNTA('${name}'!B6:B${Math.max(6,rows.length + 5)})`]];
    summary.getRange('D' + (14 + i)).values = [[note]];
  }
  if (data.platform === 'Windows') {
    summary.getRange('B21').values = [['原表已对齐']];
    summary.getRange('C21').formulas = [[`=COUNTIF('API 清单'!$K$6:$K${end},B7)`]];
    summary.getRange('D21').values = [['原判保存在「API 清单」的「原 API 结论」列。上方统计采用统一复核结论。']];
  }
  summary.getRange('B19').values = [['三平台共同已对齐']];
  summary.getRange('C19').formulas = [[`=COUNTIFS('三平台对照'!C6:C${end},B7,'三平台对照'!D6:D${end},B7,'三平台对照'!E6:E${end},B7)`]];
  summary.getRange('D19').values = [[data.versions.join('，')]];
  summary.getRange('D19').format.wrapText = true;
  summary.getRange('B20').values = [['待证分支']];
  summary.getRange('C20').formulas = [[`=COUNTA('待证分支'!B6:B${Math.max(6,data.pending.length + 5)})`]];
  summary.getRange('D20').values = [['按待核形参或无参接口拆分。分支数和 API 数分别统计。']];
  summary.getRange('B6:D28').format.rowHeight = 14;
  summary.getRange('C7:C28').format.horizontalAlignment = 'center';
  summary.getRange('B19:D19').format.rowHeight = 34;
  summary.getRange('C7:C28').setNumberFormat('#,##0');
  book.recalculate();
  const values = [...summary.getRange('C7:C10').values.flat(),
    ...summary.getRange('C14:C' + (13+detail.length)).values.flat(), summary.getRange('C19').values[0][0]];
  const expected = [...data.counts.map(([, n]) => n), data.index.length, ...detail.map(([, rows]) => rows.length),
    data.comparison.filter(row => row.slice(1,4).every(s => s === '已对齐')).length];
  if (data.rows.length) {
    values.push(summary.getRange('C20').values[0][0]);
    expected.push(data.pending.length);
    for (const [i, [label]] of summary.getRange('B23:B28').values.entries()) {
      values.push(summary.getRange('C' + (23+i)).values[0][0]);
      expected.push(data.rows.filter(r => r[2] === label).length);
    }
  }
  values.push(...summary.getRange('C30:C35').values.flat(), summary.getRange('C37').values[0][0]);
  expected.push(...data.limits.map(([, n]) => n), data.matched);
  values.push(...summary.getRange('C40:C46').values.flat(), ...summary.getRange('C48:C49').values.flat());
  expected.push(...data.actions.map(([, n]) => n), data.counts[1][1], data.tasks.length, data.external.length);
  values.push(...summary.getRange('C52:C55').values.flat());
  expected.push(...data.overlap.map(([, n]) => n));
  if (values.some((n, i) => n !== expected[i])) throw Error(data.platform + ' counts differ: ' + values + ' vs ' + expected);
  const inspect = await book.inspect({kind:'table', range:'总览!B6:D11', include:'values,formulas', tableMaxRows:6, tableMaxCols:3});
  if (!inspect.ndjson.includes('SDK API')) throw Error('Missing overview');
  const errors = await book.inspect({ kind:'match',
    searchTerm:'#REF!|#DIV/0!|#VALUE!|#NAME\\?|#NUM!|#NULL!|#SPILL!|#CALC!', options:{useRegex:true,maxResults:5} });
  if (errors.ndjson.includes('"kind":"match"')) throw Error(errors.ndjson.slice(0, 500));
  const xlsx = await SpreadsheetFile.exportXlsx(book);
  await writeFile(join(process.argv[2], `ReaWebAPI-${data.version}-${data.platform}.xlsx`), xlsx.data);
}

let input = '';
process.stdin.setEncoding('utf8');
for await (const chunk of process.stdin) input += chunk;
for (const data of JSON.parse(input)) await exportReport(data);
