"""Check the platform ledgers and publish Native SDK validation summaries."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

if __package__:
    from .native_registry import inventory, sdk_declarations
else:
    from native_registry import inventory, sdk_declarations


ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs/native-api/validation"
SDK = ROOT / "src/vendor/reaper-sdk"
OUTPUT = ROOT / "outputs/native-validation"
PLATFORMS = {"windows": "Windows", "macos": "macOS", "linux": "Linux"}
REVIEW_STATUS = {"aligned": "已对齐", "restricted": "未对齐", "pending": "待证"}
PATHS = {"direct": "run() 直调", "script": "run() 脚本", "cpp": "C++ 对照",
         "cpp_direct": "C++ 对照（直调）", "cpp_script": "C++ 对照（脚本）"}
STATUS = {"passed": "通过", "aligned": "桥接对齐", "restricted": "未对齐",
          "pending": "缺验收条件", "native_only": "仅原生对照"}
BASELINE = {"both": "双路径已返回（历史）", "unverified": "缺烟测记录"}
CLOSED = {"passed", "aligned"}
LIMITS = {
    "bridge": ("ReaWebAPI 桥接限制", "桥接预检、类型适配、对象或生命周期规则明确限制了部分模式。"),
    "sdk": ("SDK 公开约定不足", "公开声明未给出所需布局、签名、有效期或一致的返回约定。"),
    "host": ("REAPER 宿主行为", "记录原生实测结果，包括空值、未写入和无可见效果。不能据此推断宿主缺陷。"),
    "os": ("操作系统限制", "仅限记录中的平台接口、文件语义或设备环境。"),
    "conditions": ("缺少验收条件", "缺可用设备、工程场景、同条件双端记录或可观察的效果。"),
    "unknown": ("尚待确认", "参数、模式或差异归因的证据不足。"),
}


# 同一 API 的多个模式按下列顺序确定首要任务，明细仍保留所有处置。
HANDLING = {
    "fix": ("桥接待修", "类型或返回通路明确，有可单独处理的本地预检或映射缺口。"),
    "probe": ("边界待核", "先验证有效输出、资源安全或调度语义，再决定是否放宽。"),
    "contract": ("待外部契约", "需要可核实的 SDK、扩展或解码器约定。"),
    "platform": ("平台适配", "需要本平台的等效表示及所有权约定。"),
    "protect": ("保留保护", "保留存储、算术、资源或事务保护。"),
    "conditions": ("待补条件", "缺少可复现的场景或完整观察。"),
}
EXTERNAL = {"contract": "sdk", "platform": "os"}


def unique_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate JSON key: {key}")
        result[key] = value
    return result


def check_keys(actual, expected, label):
    missing, extra = sorted(set(expected) - set(actual)), sorted(set(actual) - set(expected))
    if missing or extra:
        raise ValueError(f"{label}: missing {missing}, unknown {extra}")


def sdk_notes(block, name):
    lines = [line.strip()[2:].strip() for line in block.splitlines() if line.strip().startswith("//")]
    return "\n".join(line for line in lines if line != name).strip() or "头文件未附详细模式说明。"


def sdk_sections(text):
    # Preserve the source ledger's section numbers without cutting SDK comments mid-line.
    section = ""
    for line in text.splitlines():
        if section and len(section) + 1 + len(line) > 900:
            yield section
            section = ""
        section = (section + "\n" + line).strip()
    if section:
        yield section


def require_text(row, fields, label):
    for field in fields:
        if not isinstance(row.get(field), str) or not row[field].strip():
            raise ValueError(f"{label}: missing {field}")


def sdk_fingerprint(registry):
    declarations = {n: [r["signature"], [p["direction"] for p in r["parameters"]]]
                    for n, r in registry.items()}
    return hashlib.sha256(json.dumps(declarations, sort_keys=True).encode()).hexdigest()


def limit_text(keys):
    return "、".join(label for key, (label, _) in LIMITS.items() if key in keys) or "—"


def validate_limits(row, label, required=False):
    keys = row.get("limit_sources", [])
    if (not isinstance(keys, list) or (required and not keys) or
            set(keys) - LIMITS.keys() or len(set(keys)) != len(keys)):
        raise ValueError(f"{label}: missing, duplicate or invalid limit sources")
    return set(keys)


def validate_handling(row, sources, label):
    sources = set(sources)
    actions = row.get("handling", {})
    if not isinstance(actions, dict) or actions.keys() - HANDLING.keys():
        raise ValueError(f"{label}: unknown handling")
    if "bridge" in sources and not actions:
        raise ValueError(f"{label}: missing disposition for bridge restriction")
    if "bridge" not in sources and actions.keys() & {"fix", "probe", "protect"}:
        raise ValueError(f"{label}: cannot assign bridge work without a bridge restriction")
    for action, source in EXTERNAL.items():
        allowed = {source, "host"} if action == "contract" else {source}
        if (source in sources and action not in actions) or (action in actions and not sources & allowed):
            raise ValueError(f"{label}: {action} must match its source evidence")
    if "conditions" in actions and "conditions" not in sources:
        raise ValueError(f"{label}: missing condition evidence")
    if ("host_observation" in row) != ("host" in sources):
        raise ValueError(f"{label}: host observation and source must agree")
    if "host_observation" in row:
        require_text(row, ["host_observation"], label)
    require_text(actions, actions, label)


def validate_match(row, apis):
    label = row.get("name", row.get("case"))
    status = row.get("status")
    keys = validate_limits(row, label, required=status in ("pending", "native_only", "restricted"))
    if ("bridge" in keys) != (status == "restricted"):
        raise ValueError(f"{label}: bridge restriction disagrees with case status")
    if "cpp_match" not in row:
        if status == "aligned":
            raise ValueError(f"{label}: missing scope of C++ comparison")
        return
    match = row["cpp_match"]
    require_text(match, ["scope"], label)
    if type(match.get("partial", False)) is not bool:
        raise ValueError(f"{label}: partial must be a boolean")
    if status is None and (row["path"] not in ("call", "run", "call / run") or
                           row["result"] in ("未通过", "失败", "fail")):
        raise ValueError(f"{label}: missing Windows bridge evidence")
    if row.get("result") in ("blocked", "受限") and not match.get("partial"):
        raise ValueError(f"{label}: only the verified part of a blocked case can match")
    subset = match.get("apis", apis)
    if (not subset or not isinstance(subset, list) or set(subset) - set(apis) or
            len(set(subset)) != len(subset) or row["path"].startswith(("cpp", "C++")) or
            status == "native_only" or (status == "aligned" and set(subset) != set(apis))):
        raise ValueError(f"{label}: invalid scope or native-only comparison")
    if status in ("pending", "restricted") and not row.get("references", "").strip():
        raise ValueError(f"{label}: partial comparison requires references")
    if validate_limits(match, label) - {"host", "os", "conditions"}:
        raise ValueError(f"{label}: separate unresolved restrictions from the matching result")


def validate_reviews(data, registry):
    reviews = data["reviews"]
    check_keys(reviews, registry, data["platform"] + " API")
    cases = defaultdict(dict)
    for c in data.get("cases", []):
        for n in c["apis"]:
            cases[n][c["name"], c["path"]] = c["status"]
    for name, review in reviews.items():
        require_text(review, ["status", "scope"], name)
        status = review["status"]
        if status not in REVIEW_STATUS:
            raise ValueError(f"{name}: unknown API review status")
        expected = [p["name"] for p in registry[name]["parameters"]]
        for key in expected:
            sample = sample_count(data, name, key)
            if "comparison_case" not in sample:
                continue
            label = sample["comparison_case"]
            records = review.get("history", data.get("cases", []))
            paths = {c["path"] for c in records if c.get("case", c.get("name")) == label
                     and name in c.get("apis", [name]) and match_for(c, name)
                     and (c.get("status") in CLOSED or c.get("result") == "通过")}
            required = {"call", "run"} if data["platform"] == "windows" else {"direct", "script"}
            if not has_sample(sample) or not required <= paths:
                raise ValueError(f"{name}.{key}: missing two-path C++ comparison for {label}")
        modes = review.get("open_modes", {})
        if not isinstance(modes, dict) or (modes and status == "aligned"):
            raise ValueError(f"{name}: open_modes disagrees with API review status")
        for mode, item in modes.items():
            require_text(item, ["host_effect", "follow_up"], f"{name} / {mode}")
            limits = validate_limits(item, f"{name} / {mode}", required=True)
            validate_handling(item, limits, f"{name} / {mode}")
            if status == "pending" and "bridge" in limits:
                raise ValueError(f"{name}: pending mode contains a bridge restriction")
            keys = item["parameters"]
            if not mode.strip() or not isinstance(keys, list) or len(set(keys)) != len(keys) or set(keys) - set(expected):
                raise ValueError(f"{name}: invalid mode or parameter references: {mode} {keys}")
        if status == "restricted" and not any("bridge" in m["limit_sources"] for m in modes.values()):
            raise ValueError(f"{name}: missing restricted mode")
        if data["platform"] != "windows":
            linked = cases[name]
            if "restricted" in linked.values() and status != "restricted":
                raise ValueError(f"{name}: unresolved bridge restriction")
            if "readback" in review and type(review["readback"]) is not bool:
                raise ValueError(f"{name}: invalid readback flag")
            if status == "aligned":
                if set(linked.values()) - CLOSED or data["api_baseline"][name] != "both":
                    raise ValueError(f"{name}: open cases or missing baseline")
                if review.get("case"):
                    for path in ("direct", "script"):
                        if linked.get((review["case"], path)) not in CLOSED:
                            raise ValueError(f"{name}: missing evidence for {path}")
                    for path in ("call", "run"):
                        if review["observations"][path] is None or not re.fullmatch(
                                "[a-f0-9]{64}", review["observation_sha256"][path]):
                            raise ValueError(f"{name}: missing observation for {path}")
                elif (expected or not review.get("readback") or registry[name]["write"]
                      or registry[name].get("constraint") or
                      registry[name]["returnType"] not in ("bool", "int", "double", "const char*")):
                    raise ValueError(f"{name}: a baseline cannot close this API")
                for p in expected:
                    sample = data["parameter_samples"][f"{name}.{p}"]
                    if not (sample["inputs"] or sample["outputs"]):
                        raise ValueError(f"{name}.{p}: missing samples")
            continue

        require_text(review, ["summary", "contract", "dispatch", "implementation"], name)
        params = review["parameters"]
        check_keys(params, expected, name)
        for key, rules in params.items():
            require_text(rules, ["js", "rule"], f"{name}.{key}")
        if status == "pending" and not modes:
            raise ValueError(f"{name}: missing pending modes")
        history = review["history"]
        if not isinstance(history, list) or (not history and review["status"] != "pending"):
            raise ValueError(f"{name}: missing historical evidence")
        for record in history:
            require_text(record, ["case", "path", "result", "detail"], name)
            validate_match(record, [name])
            validate_trace(record, [name])
            if "sha256_prefix" in record and not re.fullmatch("[0-9a-fA-F]{12}", record["sha256_prefix"]):
                raise ValueError(f"{name}: incorrect evidence SHA-256 prefix")
        if status == "aligned":
            paths = {p for h in history if h["result"] == "通过" for p in h["path"].split(" / ")}
            if not {"call", "run"} <= paths:
                raise ValueError(f"{name}: missing Windows path evidence")
            if expected and all(h["case"] in ("固定样例读回", "0.3.10.2 当前构建宿主基线")
                                for h in history if h["result"] == "通过"):
                raise ValueError(f"{name}: no mode evidence beyond the baseline")


def validate_trace(row, names):
    if "trace" not in row:
        return
    trace = row["trace"]
    require_text(trace, ["source"], names)
    if not trace["apis"] or set(trace["apis"]) - set(names):
        raise ValueError(f"{names}: unrelated trace")
    if row.get("status") not in CLOSED and row.get("result") != "通过":
        raise ValueError(f"{names}: trace attached to unsuccessful record")
    for name, item in trace["apis"].items():
        require_text(item, ["args", "result"], name)


def validate(data, platform, registry, commit):
    host = data["host"].split("/")
    if (data["platform"] != platform or len(host) != 2 or not host[0] or
            not host[1].lower().startswith(platform + "-") or not re.fullmatch(r"\d+(?:\.\d+)+", data["version"])):
        raise ValueError(f"Invalid platform, host or version for {platform}")
    if data["sdk_commit"] != commit:
        raise ValueError("SDK revision changed. Review declarations and evidence before updating sdk_commit")
    if data["sdk_fingerprint"] != sdk_fingerprint(registry):
        raise ValueError(f"SDK signatures or directions changed. Review before adopting {sdk_fingerprint(registry)}")
    for source in [*data["sources"], *([data["sample_archive"]] if platform == "windows" else [])]:
        require_text(source, ["file", "sha256"], platform)
        if not re.fullmatch("[a-f0-9]{64}", source["sha256"]):
            raise ValueError(f"{platform}: invalid source digest")
    if "parameter_samples" not in data:
        raise ValueError("Missing per-parameter ledger")
    params = {name + "." + p["name"] for name, entry in registry.items() for p in entry["parameters"]}
    check_keys(data["parameter_samples"], params, "SDK parameters")
    for key, sample in data["parameter_samples"].items():
        if any(type(sample[k]) is not int or sample[k] < 0 for k in ("inputs", "outputs")):
            raise ValueError(f"{key}: invalid sample count")
        if (sample["inputs"] or sample["outputs"]) and not sample["source"].strip():
            raise ValueError(f"{key}: missing sample source")
        if "trace" in sample:
            trace = sample["trace"]
            require_text(trace, ["args"], key)
            if (not trace["paths"] or set(trace["paths"]) - {"call", "run"} or
                    not sample["inputs"] or (trace["out"] and not sample["outputs"]) or
                    any(type(v) is not bool for v in trace.get("bools", []))):
                raise ValueError(f"{key}: inconsistent sample trace")

    if platform == "windows":
        validate_reviews(data, registry)
        return
    check_keys(data["api_baseline"], registry, "SDK API")
    if set(data["api_baseline"].values()) - BASELINE.keys():
        raise ValueError("Unknown API baseline status")
    seen = set()
    if not isinstance(data["cases"], list) or not data["cases"]:
        raise ValueError("Expected a nonempty case list")
    for row in data["cases"]:
        key = row["name"], row["path"]
        if key in seen:
            raise ValueError(f"Duplicate case: {key}")
        seen.add(key)
        if row["path"] not in PATHS or row["status"] not in STATUS:
            raise ValueError(f"{key}: invalid path or status")
        apis = row["apis"]
        if not isinstance(apis, list) or not apis or len(set(apis)) != len(apis) or set(apis) - registry.keys():
            raise ValueError(f"{key}: invalid API references {apis}")
        required = ["name", "version", "evidence"]
        if row["status"] != "passed":
            required.extend(["operation", "parameters", "host_effect", "follow_up"])
        require_text(row, required, key)
        validate_match(row, apis)
        validate_trace(row, apis)
        if row["status"] == "restricted" or "handling" in row:
            validate_handling(row, row.get("limit_sources", []), key)
        if row["status"] == "aligned" and (row["path"].startswith("cpp") or not row.get("references", "").strip()):
            raise ValueError(f"{key}: missing C++ comparison references")
        if "extension_sha256" in row and not re.fullmatch("[0-9a-fA-F]{64}", row["extension_sha256"]):
            raise ValueError(f"{key}: incorrect extension SHA-256")
    validate_reviews(data, registry)


def md_row(cells):
    return "| " + " | ".join(c.replace("|", "\\|").replace("\n", "<br>") for c in cells) + " |"


def sample_count(data, name, param):
    return data.get("parameter_samples", {}).get(name + "." + param, {})


def has_sample(sample):
    return bool(sample.get("inputs") or sample.get("outputs"))


def evidence_summary(data, name, item, cases, params):
    if "history" in item:
        if "original" in item and item["summary"] == item["original"]["summary"]:
            return "原表记录\n" + item["summary"]
        return item["summary"]
    evidence = [BASELINE[data["api_baseline"][name]]]
    if item.get("readback"):
        evidence.append("固定样例双路径读回相同")
    if cases:
        evidence.append(f"关联用例 {sum(c['status'] in CLOSED for c in cases)}/{len(cases)} 已结")
    if params:
        count = sum(has_sample(sample_count(data, name, p)) for p in params)
        evidence.append(f"有样本的参数 {count}/{len(params)}")
    if item.get("case"):
        evidence.append(item["case"])
    return "。".join(evidence) + "。"


def action_labels(actions):
    return "、".join(label for key, (label, _) in HANDLING.items() if key in actions)


def primary_action(item, cases):
    if item["status"] != "restricted":
        return "待补证据" if item["status"] == "pending" else "已对齐"
    modes = item["open_modes"].values()
    kinds = {key for row in (*modes, *cases) if "bridge" in row.get("limit_sources", [])
             for key in row["handling"]}
    return next(label for key, (label, _) in HANDLING.items() if key in kinds)


def mode_action(row):
    if row.get("handling"):
        return action_labels(row["handling"])
    if "sdk" in row.get("limit_sources", []):
        return "待外部契约"
    return "待补条件" if "conditions" in row.get("limit_sources", []) else "待补证据"


def open_rows(data, name, item, cases, params):
    for label, mode in item.get("open_modes", {}).items():
        yield [name, "未对齐" if "bridge" in mode["limit_sources"] else "待证", label, ", ".join(mode["parameters"]),
               mode["host_effect"], mode["follow_up"], mode.get("source", "Windows 审查记录"), limit_text(mode["limit_sources"]),
               mode_action(mode)]
    for c in cases:
        if c["status"] not in CLOSED:
            status = "restricted" if c["status"] == "restricted" else "pending"
            yield [name, REVIEW_STATUS[status], c["operation"], c["parameters"], c["evidence"],
                   c["follow_up"], c["name"] + " / " + c["path"], limit_text(c["limit_sources"]), mode_action(c)]
    if item["status"] == "pending" and not item.get("open_modes"):
        missing = [p for p in params if not has_sample(sample_count(data, name, p))]
        paths = {c["path"] for c in cases if c["status"] in CLOSED}
        absent = [PATHS[p] for p in ("direct", "script") if p not in paths]
        single_bool = [p for p in params if params[p]["type"] == "bool" and
                       sample_count(data, name, p).get("inputs") == 1]
        reasons = []
        if missing:
            reasons.append("未记录参数样本 " + ", ".join(missing))
        if absent:
            reasons.append("缺专项路径 " + "、".join(absent))
        if single_bool:
            reasons.append("仅有单一布尔值样本 " + ", ".join(single_bool))
        if not reasons:
            reasons.append("已录场景尚未覆盖全部适用模式。")
        reason = "\n".join(reasons)
        yield [name, "待证", item["scope"], ", ".join(params), reason,
               "按 SDK 约定补核" + item["scope"] + "，记录实际参数与结果。", "参数及路径复核", limit_text(["unknown"]), "待补证据"]


def param_rules(param):
    rules = {k: v for k, v in param.items() if k not in ("name", "type", "direction")}
    labels = ["32 位有符号坐标"] if rules.pop("fullWindowsCoordinates", False) else []
    labels.extend(f"{k} {json.dumps(v, ensure_ascii=False)}" for k, v in rules.items())
    return "、".join(labels) or "按 ABI 类型校验"


def js_mapping(param):
    if param["direction"] == "out":
        return "输出参数，按约定读取回写值"
    if param.get("encoding"):
        return param["encoding"]
    t = param["type"]
    if t in ("char*", "const char*"):
        return "UTF-8 文本或约定的缓冲区"
    if "*" in t:
        return "按类型传入句柄、缓冲区或托管值"
    return {"bool": "布尔值", "double": "双精度数", "float": "单精度数"}.get(t, t)


def match_for(row, name):
    match = row.get("cpp_match", {})
    if name and name not in match.get("apis", [name]):
        return {}
    return match


def record_columns(row, name=None):
    match = match_for(row, name)
    limits = set(row.get("limit_sources", [])) | set(match.get("limit_sources", []))
    if not match:
        return [limit_text(limits), "", ""]
    limited = match.get("partial") or row.get("status") in ("pending", "restricted")
    suffix = "（限所列子项）" if limited else ""
    return [limit_text(limits), "桥接对齐" + suffix, match["scope"]]


def review_limits(name, item, cases):
    modes = item.get("open_modes", {})
    keys = {key for mode in modes.values() for key in mode["limit_sources"]}
    if item["status"] == "pending" and not modes:
        keys.add("unknown")
    for row in item.get("history", cases):
        keys.update(row.get("limit_sources", []))
        keys.update(match_for(row, name).get("limit_sources", []))
    return limit_text(keys)


def findings(name, item, cases, open_modes):
    # 同一证据可用于多条复验计划。按已证范围及原生对照编号归并，不合并剩余条件。
    groups = defaultdict(list)
    for row in item.get("history", cases):
        match = match_for(row, name)
        if not match:
            continue
        case = row.get("case", row.get("name"))
        ref = row.get("references", "").split("，观察")[0]
        loc = ref or case
        sources = limit_text(match.get("limit_sources", []))
        groups[match["scope"], sources, loc].append((case, row["path"]))
    for (scope, sources, ref), records in groups.items():
        paths = "、".join(dict.fromkeys(PATHS.get(p, p) for _, p in records))
        cases_used = "、".join(dict.fromkeys(case for case, _ in records))
        yield [name, "桥接对齐", sources, scope, paths, ref if ref == cases_used else ref + "\n" + cases_used]
    for _, status, label, _, effect, _, loc, sources, _ in open_modes:
        if sources != limit_text(["unknown"]):
            yield [name, status, sources, label, effect, loc]


def treatment_rows(name, item, primary):
    for mode, row in item.get("open_modes", {}).items():
        if "bridge" not in row["limit_sources"]:
            continue
        for key, reason in row["handling"].items():
            yield [name, primary, HANDLING[key][0], mode, ", ".join(row["parameters"]),
                   reason, row["follow_up"], row.get("source", "Windows 审查记录")]


def external_rows(name, item, cases, results):
    for mode, row in item.get("open_modes", {}).items():
        ref = row.get("source", "Windows 审查记录")
        for key, source in EXTERNAL.items():
            if key in row.get("handling", {}):
                origin = source if source in row["limit_sources"] else "host"
                yield [name, LIMITS[origin][0], HANDLING[key][0], mode, row["handling"][key], ref]
        if "host_observation" in row:
            yield [name, LIMITS["host"][0], "宿主观察", mode, row["host_observation"], ref]
    for c in cases:
        for source in ("sdk", "host", "os"):
            if source in c.get("limit_sources", []):
                note = c.get("observation") or c["evidence"]
                yield [name, LIMITS[source][0], "仅原生对照" if c["status"] == "native_only" else mode_action(c),
                       c["operation"], note, c["name"] + " / " + c["path"]]
    for _, status, sources, scope, paths, ref in results:
        if status == "桥接对齐":
            for key in ("host", "os"):
                if LIMITS[key][0] in sources.split("、"):
                    yield [name, LIMITS[key][0], status, scope, paths, ref]


CALL_PATHS = {"call": "direct", "run": "script"}


def case_path(path):
    return PATHS.get(CALL_PATHS.get(path, path), path)


def windows_kind(row):
    if row["case"] in ("固定样例读回", "0.3.10.2 当前构建宿主基线"):
        return "固定样例" if row["case"] == "固定样例读回" else "基础调用"
    if row["path"] in CALL_PATHS:
        return "专项调用"
    if row["path"] in ("C++ SDK", "Windows C++ SDK", "C++ 原生", "C++"):
        return "原生对照"
    return "条件与审查"


def windows_cases(reviews):
    # Preserve each attempt. Only share a row across APIs with identical provenance and evidence.
    groups = {}
    for name, item in reviews.items():
        for i, r in enumerate(item["history"], 1):
            kind = windows_kind(r)
            if kind not in ("专项调用", "原生对照"):
                continue
            ref = f"{name}#{i}"
            key = tuple(r.get(k) for k in ("case", "path", "result", "version", "sha256_prefix",
                                            "method", "detail", "references", "host_effect"))
            key += (json.dumps(r.get("cpp_match"), sort_keys=True),)
            if key not in groups or name in groups[key]["apis"]:
                if key in groups:
                    key += (ref,)
                raw = r["result"]
                match = r.get("cpp_match", {})
                host = "host" in match.get("limit_sources", [])
                status = "archive"
                if kind == "原生对照":
                    if raw in ("通过", "宿主行为已确认", "C++ 原生对照"):
                        status = "passed"
                elif raw == "通过":
                    status = "aligned" if host and not match.get("partial") else "passed"
                effect = r.get("host_effect") or (match["scope"] if host else "")
                if not effect and raw.startswith(("宿主", "SDK 启动成功", "C++ 和桥接均")):
                    effect = raw
                c = dict(name=r["case"], path=r["path"], apis=[], raw=raw, status=status,
                         version=r.get("version", "历史版本未注明"),
                         operation=r.get("method", ""), evidence=r["detail"], host_effect=effect,
                         prefix=r.get("sha256_prefix", ""), refs=[], references=r.get("references", ""),
                         trace={"apis": {}, "source": ""}, cpp_match=match)
                groups[key] = c
            c = groups[key]
            c["apis"].append(name)
            c["refs"].append(ref)
            if "trace" in r:
                c["trace"]["apis"].update(r["trace"]["apis"])
                c["trace"]["source"] = "、".join(dict.fromkeys(
                    filter(None, [c["trace"]["source"], r["trace"]["source"]])))
    yield from groups.values()


def case_detail(c, version):
    trace = c.get("trace", {})
    def values(field):
        return "\n".join((n + " · " if len(c["apis"]) > 1 else "") + v[field]
                         for n, v in trace.get("apis", {}).items())
    status = c["status"]
    result = "历史记录" if status == "archive" else STATUS[status]
    match = c.get("cpp_match", {})
    limits, verdict, scope = record_columns(c)
    if match.get("apis"):
        scope = ", ".join(match["apis"]) + " · " + scope
        verdict = "桥接对齐（限所列子项）"
    raw = c.get("raw", result)
    native = status == "native_only" or c["path"].startswith(("C++", "Windows C++", "cpp"))
    sdk = c["evidence"] if native else ("同条件一致，见一致范围" if match else "")
    if match and not native:
        try:
            observed = json.loads(c["evidence"])
        except ValueError:
            observed = {}
        if isinstance(observed, dict):
            fields = {k: v for k, v in observed.items() if k == "cpp" or k.startswith("native")}
            if fields:
                sdk = json.dumps(fields, ensure_ascii=False)
    if not sdk and raw.startswith("C++"):
        sdk = raw
    bridge = values("result")
    if not bridge and not native:
        bridge = "见证据及一致范围" if match else "未另列返回，见证据"
    source = c.get("log") or trace.get("source", "")
    refs = "、".join(filter(None, [c.get("references", ""), "、".join(c.get("refs", []))]))
    applicability = "本版记录" if c["version"] == version else "历史依据，限原条件"
    if "累计" in c["version"]:
        applicability = "归档版本，实测版本未单列"
    action = {"archive": "仅供追溯", "passed": "保留通过记录", "aligned": "保留对照范围",
              "native_only": "仅供原生对照", "pending": "待补条件"}.get(status) or mode_action(c)
    if native and status == "passed":
        action = "保留原生记录"
    if status == "archive":
        applicability += "，不作现状判定"
    effect = c.get("host_effect") or (scope if "host" in match.get("limit_sources", []) else "")
    return [c["name"], case_path(c["path"]), result, c["version"], ", ".join(c["apis"]),
            c.get("operation", ""), "\n".join(filter(None, [c.get("parameters"), values("args")])),
            c["evidence"], effect, c.get("observation", ""), c.get("follow_up", ""),
            refs, source, c.get("extension_sha256") or c.get("prefix", ""), limits, verdict, scope,
            raw, bridge, sdk, applicability, action, "原生对照" if native else "专项调用"]


def host_effects(reviews, details):
    yield from (r for r in details if r[8])
    for name, review in reviews.items():
        for mode, r in review.get("open_modes", {}).items():
            if not r.get("host_observation"):
                continue
            yield [mode, "模式审查", "宿主观察", r.get("version", "历史版本未注明"), name, mode,
                   ", ".join(r["parameters"]), r["host_effect"], r["host_observation"], "",
                   r["follow_up"], f"{name}.open_modes", r.get("source", ""), "",
                   limit_text(r["limit_sources"]), "", "", "", "", "", "限所列观察",
                   mode_action(r), "模式审查"]


def sample_state(p, sample):
    trace = sample.get("trace", {})
    if not has_sample(sample):
        return "未定位样本"
    if p["direction"] != "in" and not sample["outputs"]:
        return "未定位显式回写"
    if not trace:
        return "仅有样本统计"
    if p["type"] == "bool":
        return {0: "布尔取值待核", 1: "单一布尔值", 2: "已见两种布尔值"}[len(trace["bools"])]
    if p["direction"] != "in" and trace["out"] == "null":
        return "仅见 null 回写"
    if p["direction"] != "in":
        return "已见回写"
    return "仅见 null" if trace.get("non_null") is False else "已见实参"


def parameter_check(p, sample):
    """Only propose branches not already evidenced by individual values."""
    kind, key = p["type"], p["name"]
    trace = sample.get("trace", {})
    checks = []
    if p.get("nullable") or p.get("omitOutput"):
        if not trace.get("null"):
            checks.append("核对可选参数省略或 null 的语义")
        if not trace.get("non_null") and p["direction"] != "out":
            checks.append("核对有效非空输入")
    if "capacityFor" in p:
        checks.append("核对有效容量、恰好容纳及截断时的长度")
    elif "capacity" in p:
        checks.append(f"联查 {p['capacity']}、实际写入长度及终止边界")
    elif p["direction"] != "in":
        checks.append("比对初值与回写" if p["direction"] == "inout" else "核对返回状态和显式回写")
    elif kind == "bool":
        values = trace.get("bools", [])
        if len(values) == 1:
            checks.append("核对 " + str(not values[0]).lower() + " 的效果")
        elif not values:
            checks.append("定位 true、false 分支及各自效果")
        else:
            checks.append("两值均有样本，只核未证组合和效果")
    elif kind == "ReaProject*":
        checks.append("核对工程归属及切换时的目标工程")
    elif kind == "const char*":
        checks.append("核对名称匹配与未命中结果" if "name" in key.lower() else "核对文本内容、编码及读回")
    elif re.fullmatch(r"(const )?(int|float|bool|double)\*", kind):
        checks.append("核对指向的数值及适用的缺省行为")
    elif kind in ("void*", "char*", "char**", "const GUID*", "LICE_pixel_chan*"):
        checks.append("核对表示、长度及有效期")
    elif kind.endswith("*") or kind == "HWND":
        checks.append("核对对象归属和使用期")
    elif "(*" in kind:
        checks.append("核对回调签名、调用时机与异常处理")
    elif "values" in p or re.search("flag|mode|mask|which|type", key, re.I):
        checks.append("按约定比对枚举值或允许的标志组合")
    elif re.search("index|idx|number|slot", key, re.I):
        checks.append("核对首末有效索引及已声明的特殊值")
    elif kind in ("float", "double"):
        checks.append("核对单位、精度与有效边界")
    else:
        checks.append("结合 SDK 约定核对有效取值与返回")
    if "bounds" in p:
        checks.append("登记范围 " + " 至 ".join(map(str, p["bounds"])))
    if "values" in p:
        checks.append("登记取值 " + ", ".join(map(str, p["values"][:8])) +
                      (" 等，见 SDK 约定及参数规则" if len(p["values"]) > 8 else ""))
    return "，".join(checks)


# Review targets describe fixtures, never a measurement or an additional SDK constraint.
SCENARIOS = [
    (r"AnyTrackSolo$", "无独奏、有独奏时对照工程状态和布尔返回"),
    (r"APIExists$", "已注册名称与不存在名称分别查询"),
    (r"GetCursorContext", "包络、轨道、媒体项及失焦时的上下文"),
    (r"GetCurrentProjectInLoadSave", "加载或保存回调内外核对工程身份"),
    (r"GetPlayState|On(Play|Stop|Pause)Button", "播放、暂停或停止时核对状态位和位置"),
    (r"GetOutputLatency|Audio_IsPreBuffer", "核对设备配置、缓冲阶段和 SDK 读数"),
    (r"Get(MainHwnd|TooltipWindow)|Splash_GetWnd|MIDIEditor_GetActive", "对照实际窗口身份、显示状态和可用期"),
    (r"plugin_get.*FilterList", "比对过滤器条目、分隔和结尾"),
    (r"__mergesort$", "核对记录尺寸、等键顺序和暂存区边界"),
    (r"Undo_", "空历史、有效条目和撤销重做后的读回"),
    (r"(?:Take|Track)FX_.*(?:Param|EQ)", "有效 FX、参数索引或标识及参数读回"),
    (r"(?:Take|Track)FX_.*(?:Pin|IOSize)", "核对实际通道布局、引脚及掩码"),
    (r"(?:Take|Track)FX_", "按适用的 FX 链、实例归属和启用状态核对"),
    (r"MIDI_EnumSel", "空选择、起始哨兵、逐个枚举至结束"),
    (r"MIDI_Get.*(?:PPQ|Proj)", "在拍号或速度点两侧核对 PPQ、拍位与时间"),
    (r"MIDI_.*CC", "核对控制器事件、声道、位置及适用的曲线"),
    (r"MIDI_(?!eventlist)", "对照同一 take 的事件类型、位置与数量"),
    (r"MIDIEditor_", "核对目标编辑器、活动 take 与编辑器状态"),
    (r"(?:TimeMap|Master_GetPlayRate|FindTempo|GetTempo)", "固定速度及变速、拍号边界两侧读回"),
    (r"Count|Get(?:Num|TakeNum|MediaItemNum|TrackNum)", "空集合与非空集合对照实际数量"),
    (r"Enum", "核对首项、后续项、结束标志和有效输出"),
    (r".*Envelope|Scale(?:From|To)EnvelopeMode", "核对包络归属、缩放或适用的点位边界"),
    (r"GetTrack(?:Send|Receive|UI)", "按发送、接收或轨道控件的实际状态对照"),
    (r"(?:Is|Has)", "构造条件成立与不成立的有效场景"),
    (r"parse|format_|DB2SLIDER|SLIDER2DB|Master_Normalize", "对照单位、格式、有效边界及转换精度"),
    (r"LICE_.*Create|MIDI_eventlist_Create|Resampler_Create", "核对创建结果、使用期和释放责任"),
    (r"LICE_", "按适用的尺寸、裁剪和模式核对像素或对象状态"),
    (r"GetMediaSource|PCM_Source", "按源类型核对原始属性、对象归属和使用期"),
    (r"GetToggleCommandState", "切换动作与无切换状态动作的读回"),
    (r"CSurf_", "核对目标控件、动作参数与工程读回"),
    (r"Get.*(?:Marker|Region)", "核对标记与区间、位置及未命中时的返回"),
]


def scenario(name, entry):
    for pattern, target in SCENARIOS:
        if re.match(pattern, name):
            return target
    if entry["write"]:
        return "对照相同初态下的目标对象、返回及操作后状态"
    if "*" in entry["returnType"]:
        return "对照返回内容、空值语义及适用的对象有效期"
    return "对照同一输入下的返回值和已声明输出"


def pending_plan(data, name, item, cases, entry, notes):
    if item["status"] != "pending":
        return []
    paths = {PATHS[c["path"]] for c in cases if c["status"] in CLOSED and c["path"] in ("direct", "script")}
    for c in item.get("history", []):
        if c["result"] == "通过" and windows_kind(c) == "专项调用":
            paths.add(case_path(c["path"]))
    absent = [PATHS[p] for p in ("direct", "script") if PATHS[p] not in paths]
    coverage = "专项记录缺 " + "、".join(absent) if absent else "两路径有专项记录，组合需逐项核对"
    modes = item.get("open_modes", {})
    plan = []
    for p in entry["parameters"]:
        key = p["name"]
        linked = [v for v in modes.values() if key in v["parameters"]]
        if modes and not linked:
            continue
        sample = sample_count(data, name, key)
        trace = sample.get("trace", {})
        steps = [v["follow_up"] for v in linked if v["limit_sources"] != ["unknown"] or
                 "固定样例" not in v["host_effect"]]
        check = " ".join(dict.fromkeys(steps)) or parameter_check(p, sample)
        plan.append([name, key, p["type"], sample_state(p, sample), trace.get("args", ""),
                     trace.get("out", ""), coverage, check, entry["sdkLine"]])
    if not plan:
        result = entry["returnType"]
        check = "核对宿主状态变化及实际效果" if result == "void" else "核对返回值与对应宿主状态"
        if "*" in result or result == "HWND":
            check = "核对返回内容或对象身份、有效期和释放责任"
        plan.append([name, "返回与效果", result, "无形参" if not entry["parameters"] else "模式待证",
                     "", "", coverage, check, entry["sdkLine"]])
    for row in plan:
        row.append(scenario(name, entry))
        keywords = re.compile(r"(?<!\w)" + re.escape(row[1]) + r"(?!\w)", re.I)
        row.append(next((s for s in notes.splitlines() if keywords.search(s) and len(s) < 500),
                        notes.splitlines()[0][:420] if len(notes) < 420 else "完整说明见 SDK 约定"))
    return plan


def workbook(data, registry, declarations):
    index, params, history, notes, modes, observations = [], [], [], [], [], []
    tasks, external, pending = [], [], []
    directions = {"in": "输入", "out": "输出", "inout": "输入与回写"}
    linked = defaultdict(list)
    for c in data.get("cases", []):
        for name in c["apis"]:
            linked[name].append(c)
    reviews = data["reviews"]
    counts = Counter(r["status"] for r in reviews.values())
    for name, entry in registry.items():
        item = reviews[name]
        cases = linked[name]
        status = REVIEW_STATUS[item["status"]]
        keys = [p["name"] for p in entry["parameters"]]
        summary = evidence_summary(data, name, item, cases, keys)
        signature = entry["signature"].replace(f"(*REAPERAPI_FUNCNAME({name}))", name).rstrip(";")
        dispatch = "宿主主线程，" + ("按参数检查写入权限" if entry.get("writeWhen") else
                                      "写入" if entry["write"] else "读取")
        if entry.get("extraGrant"):
            dispatch += f"。附加权限位 {entry['extraGrant']}"
        contract = entry.get("constraint") or "按 SDK 声明及参数规则转换。"
        prior = item.get("original", item)["status"] if "history" in item else None
        open_modes = list(open_rows(data, name, item, cases, {p["name"]: p for p in entry["parameters"]}))
        sdk_text = sdk_notes(declarations[name][1], name)
        plan = pending_plan(data, name, item, cases, entry, sdk_text)
        pending.extend(plan)
        targets = {row[1]: row[7] for row in plan}
        if plan:
            for mode in open_modes:
                if mode[6] == "参数及路径复核" or "固定样例或基础返回" in mode[4]:
                    mode[5] = "见「待证分支」。" + plan[0][6] + "。仅补缺失的取值、组合或效果。"
        modes.extend(open_modes)
        results = list(findings(name, item, cases, open_modes))
        observations.extend(results)
        primary = primary_action(item, cases)
        tasks.extend(treatment_rows(name, item, primary))
        external.extend(external_rows(name, item, cases, results))
        limits = review_limits(name, item, cases)
        matched = any(r[1] == "桥接对齐" for r in results)
        index.append([name, status, item["scope"], summary, signature, item.get("contract", contract),
                      item.get("dispatch", dispatch), item.get("implementation", "tools/native_registry.py"),
                      entry["sdkLine"], REVIEW_STATUS.get(prior), len(keys), limits, "桥接对齐（限所列范围）" if matched else "", primary])
        for i, p in enumerate(entry["parameters"], 1):
            key = p["name"]
            rule = item.get("parameters", {}).get(key, {})
            sample = sample_count(data, name, key)
            related = [label for label, r in item.get("open_modes", {}).items() if key in r["parameters"]]
            scope = "关联未结模式" if related else "随整项对齐" if status == "已对齐" else "待证"
            if scope == "待证" and sample.get("comparison_case"):
                scope = "已核对所列模式"
            reasons = {k for mode in related for k in item["open_modes"][mode]["limit_sources"]}
            if not reasons and scope == "待证":
                reasons.add("unknown")
            actions = {a for m in related for a in item["open_modes"][m].get("handling", {})}
            params.append([name, i, key, p["type"], directions[p["direction"]], rule.get("js", js_mapping(p)),
                           rule.get("rule", param_rules(p)), scope, "、".join(related), sample.get("inputs"),
                           sample.get("outputs"), sample.get("source"), entry["sdkLine"], limit_text(reasons),
                           action_labels(actions) if actions else scope, sample_state(p, sample),
                           sample.get("trace", {}).get("args", ""), sample.get("trace", {}).get("out", ""),
                           "、".join(case_path(path) for path in sample.get("trace", {}).get("paths", [])),
                           targets.get(key, "")])
        for i, row in enumerate(item.get("history", []), 1):
            history.append([name, row["case"], row["path"], row["result"], row.get("method"),
                            row["detail"], row.get("sha256_prefix"), *record_columns(row, name),
                            windows_kind(row), f"{name}#{i}"])
        for c in cases:
            history.append([name, c["name"], PATHS[c["path"]], STATUS[c["status"]], c["version"],
                            c["evidence"], c.get("extension_sha256", "")[:12], *record_columns(c, name),
                            "原生对照" if c["path"].startswith("cpp") or c["status"] == "native_only" else "专项调用",
                            c["name"] + " / " + c["path"]])
        if "history" not in item:
            history.append([name, "基础调用", "直调 / 脚本", BASELINE[data["api_baseline"][name]],
                            "验收基线", "见逐项用例及参数样本。", None, "—", "", "", "基础调用", ""])
        if item.get("readback"):
            history.append([name, "固定样例读回", "直调 / 脚本", "一致", item.get("evidence_version", "0.3.10.3 累计"),
                            "同一组输入在两条路径的读回一致，未独立证明其他参数组合。", None, "—", "", "", "固定样例", ""])
        for path, observed in item.get("observations", {}).items():
            history.append([name, item["case"], path, "通过", item.get("evidence_version", "0.3.10.3 累计"),
                            json.dumps(observed, ensure_ascii=False), item["observation_sha256"][path][:12], "—", "", "",
                            "结果读回", item["case"] + " / " + CALL_PATHS[path]])
        for i, section in enumerate(sdk_sections(sdk_text), 1):
            notes.append([name, i, section, entry["sdkLine"]])
        for p in entry["parameters"]:
            rule = param_rules(p)
            if len(rule) > 800:
                # Split long enum lists in the reference sheet, not in the editable ledger.
                for i in range(0, len(rule), 760):
                    notes.append([name, p["name"], rule[i:i+760], entry["sdkLine"]])
    for row in params:
        if len(row[6]) > 800:
            row[6] = "完整规则见 SDK 约定中的同名参数。"
    totals = Counter(row[13] for row in index if row[1] == "未对齐")
    actions = [[label, totals[label], note] for label, note in HANDLING.values()]
    if sum(n for _, n, _ in actions) != counts["restricted"]:
        raise ValueError("Missing primary action for a restricted API")
    order = {label: i for i, (label, _, _) in enumerate(actions)}
    tasks.sort(key=lambda row: order[row[2]])
    external.sort(key=lambda row: (row[1], row[2], row[0].lower()))
    restricted = {row[0] for row in index if row[1] == "未对齐"}
    sdk, host = ({row[0] for row in external if row[1] == LIMITS[k][0]} & restricted for k in ("sdk", "host"))
    overlap = [["SDK 公开约定不足", len(sdk)], ["REAPER 宿主行为", len(host)],
               ["两者均涉及", len(sdk & host)], ["涉及任一来源", len(sdk | host)]]
    cases = list(windows_cases(reviews)) if data["platform"] == "windows" else data["cases"]
    details = [case_detail(c, data["version"]) for c in cases]
    effects = list(host_effects(reviews, details))
    if data["platform"] == "windows":
        linked_ids = [ref for c in cases for ref in c["refs"]]
        if Counter(linked_ids) != Counter(h[11] for h in history if h[10] in ("专项调用", "原生对照")):
            raise ValueError("Windows case/history coverage mismatch")
    if {r[0] for r in pending} != {n for n, r in reviews.items() if r["status"] == "pending"}:
        raise ValueError("Pending plan does not match pending API reviews")
    case_counts = Counter(r[2] for r in details)
    stats = [
        ["专项用例及历史尝试", len(details)],
        ["其中仅供追溯", case_counts["历史记录"]],
        ["按名称与路径去重", len({(r[0], r[1]) for r in details})],
        ["宿主效果记录", len(effects)],
        ["有输入或输出样本的形参", sum(has_sample(s) for s in data["parameter_samples"].values())],
        ["未定位样本的形参", sum(not has_sample(s) for s in data["parameter_samples"].values())],
        ["有取值摘录的形参", sum("trace" in s for s in data["parameter_samples"].values())],
        ["待证 API 的关联形参", sum(r[1] != "返回与效果" for r in pending)],
        ["仅核返回与效果的待证 API", sum(r[1] == "返回与效果" for r in pending)],
    ]
    return dict(platform=PLATFORMS[data["platform"]], version=data["version"], host=data["host"],
                sdk=data["sdk_commit"], counts=[[label, counts[s]] for s, label in REVIEW_STATUS.items()],
                index=index, params=params, notes=notes, history=history, modes=modes,
                actions=actions, tasks=tasks, external=external, overlap=overlap,
                findings=observations, matched=sum(bool(row[12]) for row in index),
                limits=[[label, sum(label in row[11].split("、") for row in index), meaning]
                        for label, meaning in LIMITS.values()],
                rows=details, effects=effects, stats=stats, pending=pending)


def markdown(data, report):
    platform = data["platform"]
    counts = Counter(r[2] for r in report["rows"])
    lines = [
        f"# {report['platform']} Native SDK 验收", "",
        f"[维护说明](README.md) · [验收数据]({platform}.json) · [三平台对照](comparison.md)", "",
        f"ReaWebAPI {data['version']} · REAPER {data['host']} · SDK `{data['sdk_commit'][:12]}`", "",
        "| SDK API | 已对齐 | 未对齐 | 待证 | 声明参数 |",
        "| ---: | ---: | ---: | ---: | ---: |",
        md_row([str(len(report["index"])), *(str(n) for _, n in report["counts"]), str(len(report["params"]))]), "",
    ]
    if platform == "windows":
        prior = Counter(v.get("original", v)["status"] for v in data["reviews"].values())
        lines += [f"原审查已对齐 {prior['aligned']} 项、未对齐 {prior['restricted']} 项、待证 {prior['pending']} 项。"
                  f"保留 {len(report['history'])} 条历史记录。固定样例不足以证明带参 API 的完整模式。"]
    lines += ["", "## 证据范围", "",
              "样本数独立于整项结论。Excel「待证分支」按形参和无参接口的返回或效果列出补核目标。", "",
              "| 统计范围 | 数量 |", "| --- | ---: |"]
    lines.extend(md_row([label, str(n)]) for label, n in report["stats"])
    lines += ["", "## 未对齐项的处理性质", "",
              "按每个 API 的首要任务计数。次要任务保留在未结模式和 Excel「处理清单」。", "",
              "| 处理性质 | API 数 | 接口 |", "| --- | ---: | --- |"]
    for label, n, _ in report["actions"]:
        names = [f"`{row[0]}`" for row in report["index"] if row[13] == label]
        lines.append(md_row([label, str(n), "、".join(names) or "—"]))
    lines += ["", "未对齐 API 中，" + "，".join(f"{label} {n} 项" for label, n in report["overlap"]) + "。"
              "来源可涉及已对齐的子项，不等同于外部缺陷或首要任务。"]
    fixes = [t for t in report["tasks"] if t[2] == HANDLING["fix"][0]]
    if fixes:
        lines += ["", "### 桥接待修", "",
                  "按代码中已确认的预检或映射缺口列入。仅限下列参数或返回路径，跨平台实测结论独立。", "",
                  "| API | 参数或模式 | 处理依据 |", "| --- | --- | --- |"]
        lines.extend(md_row([f"`{t[0]}`", t[3], t[5]]) for t in fixes)
    lines += ["", "## 限制来源", "",
              f"有 C++ 直调一致记录的 API 共 {report['matched']} 项。桥接对齐只覆盖列出的调用范围。"
              "各来源按 API 去重，同一 API 可涉及多类来源。", "",
              "| 限制来源 | 涉及 API | 判定依据 |", "| --- | ---: | --- |"]
    lines.extend(md_row([label, str(n), meaning]) for label, n, meaning in report["limits"])
    lines += ["", "## SDK、平台和宿主记录", "",
              "下列记录用于确认约定和环境。单独出现时不计入桥接待修。", "",
              "| API | 来源 | 处理性质 | 范围 | 依据 |", "| --- | --- | --- | --- | --- |"]
    for name, source, action, mode, reason, _ in report["external"]:
        if action != "桥接对齐":
            lines.append(md_row([f"`{name}`", source, action, mode, reason]))
    lines += ["", "## 桥接对齐的宿主观察", "",
              "完整对照范围及原始记录见 Excel 的「对照与限制」和「实测证据」。", "",
              "| API | 限制来源 | 同条件 C++ 对照 | 记录 |", "| --- | --- | --- | --- |"]
    for name, result, sources, scope, _, loc in report["findings"]:
        if result == "桥接对齐" and sources != "—":
            lines.append(md_row([f"`{name}`", sources, scope, loc]))
    lines += ["", "## 未对齐的参数和模式", "",
              "| API | 参数或模式 | 处理性质 | 限制来源 | 依据与边界 | 后续验收 |", "| --- | --- | --- | --- | --- | --- |"]
    pending = defaultdict(list)
    for name, status, label, keys, host, follow_up, source, sources, action in report["modes"]:
        if status == "待证":
            pending[name].append(label)
        elif source == "Windows 审查记录" or source.startswith("src/"):
            args = f"\n`{keys}`" if keys else ""
            lines.append(md_row([f"`{name}`", label + args, action, sources, host, follow_up]))
    conditional = [row for row in report["modes"] if row[1] == "待证" and
                   (row[6] == "Windows 审查记录" or row[6].startswith("src/")) and row[7] != limit_text(["unknown"])]
    if conditional:
        lines += ["", "## 另需确认的约定与条件", "",
                  "| API | 参数或模式 | 限制来源 | 观察 | 后续验收 |", "| --- | --- | --- | --- | --- |"]
        for name, _, label, _, effect, todo, _, sources, _ in conditional:
            lines.append(md_row([f"`{name}`", label, sources, effect, todo]))
    lines += ["", "## 待证索引", ""]
    if pending:
        lines += ["按未结范围分组，具体参数见验收数据和 Excel 的「未结模式」。", ""]
    else:
        lines.append("无待证 API。未对齐的参数和模式见「未结模式」。")
    groups = defaultdict(list)
    for row in report["index"]:
        if row[1] == "待证":
            groups[pending[row[0]][-1]].append(row[0])
    for label, names in groups.items():
        lines.append(f"- {label}（{len(names)}） " + "、".join(f"`{n}`" for n in names))
    labels = [*STATUS.values(), "历史记录"]
    lines += ["", "## 专项用例", "",
              "按证据记录计数。原生对照通过只确认原生路径。历史尝试保留原判，不计入当前缺口。", "",
              md_row(labels), md_row(["---:"] * len(labels)), md_row([str(counts[s]) for s in labels])]
    if platform == "windows":
        lines += ["", "「逐项用例」保留原始执行路径及历史尝试。「实测证据」另含基线、固定样例和条件审查。"
                  "未定位版本的记录仅作历史依据。宿主效果单列，未填表示没有独立登记。"]
        return "\n".join(lines).rstrip() + "\n"
    for status, title in (("restricted", "桥接限制"), ("aligned", "已对齐的调用与宿主效果"),
                          ("pending", "待补条件"), ("native_only", "仅原生对照")):
        rows = [r for r in data["cases"] if r["status"] == status]
        if not rows:
            continue
        lines += ["", f"## {title}（{len(rows)} 条）", "",
                  "| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |",
                  "| --- | --- | --- | --- | --- | --- |"]
        for r in rows:
            effect = r["host_effect"] + ("\n" + r["observation"] if r.get("observation") else "")
            cells = [f"`{r['name']}` / {r['path']}", r["operation"] + "\n" + r["parameters"],
                     record_columns(r)[0], r["evidence"], effect, r["follow_up"]]
            lines.append(md_row(cells))
    return "\n".join(lines) + "\n"


def comparison(reports):
    lines = ["# Native SDK 三平台对照", "", "[维护说明](README.md)", "",
             f"同一 SDK `{reports['windows']['sdk']}`。每个 API 每平台仅计一次。版本和架构见下表。", "",
             "| 平台 | ReaWebAPI | REAPER | 已对齐 | 未对齐 | 待证 | 合计 |",
             "| --- | --- | --- | ---: | ---: | ---: | ---: |"]
    rows = []
    for key, report in reports.items():
        lines.append(md_row([f"[{report['platform']}]({key}.md)", report["version"], report["host"],
                             *(str(n) for _, n in report["counts"]), str(len(report["index"]))]))
    for group in zip(*(r["index"] for r in reports.values()), strict=True):
        names = {r[0] for r in group}
        if len(names) != 1:
            raise ValueError("Different API orders")
        name, line, size = (group[0][i] for i in (0, 8, 10))
        rows.append([name, *(r[1] for r in group), size, line, *(r[11] for r in group), *(r[13] for r in group)])
    aligned = sum(all(s == "已对齐" for s in row[1:4]) for row in rows)
    lines += ["", f"三平台共同已对齐 {aligned} 项。托管对象的方法按返回该对象的 API 登记。"
              "待证表示证据范围有限。未对齐只涉及各平台清单列出的参数或模式。", "",
              "## 证据范围", "",
              "按各平台独立归档统计。用例名称、场景拆分及历史尝试数量不同，不能据用例数量比较对齐率。", "",
              "| 统计范围 | Windows | macOS | Linux |", "| --- | ---: | ---: | ---: |"]
    for group in zip(*(r["stats"] for r in reports.values()), strict=True):
        lines.append(md_row([group[0][0], *(str(r[1]) for r in group)]))
    lines += ["",
              "## 未对齐项的首要任务", "",
              "同一平台内每个未对齐 API 只计一次。桥接待修按已定位的适配缺口登记，边界待核须先做同条件对照。", "",
              "| 处理性质 | Windows | macOS | Linux |", "| --- | ---: | ---: | ---: |"]
    for group in zip(*(r["actions"] for r in reports.values()), strict=True):
        lines.append(md_row([group[0][0], *(str(r[1]) for r in group)]))
    fixes = [row for row in rows if HANDLING["fix"][0] in row[9:12]]
    lines += ["", f"三平台按 API 名称去重后共 {len(fixes)} 项桥接待修。各平台明细列出具体范围。"]
    if fixes:
        lines += ["", "| 桥接待修 | Windows | macOS | Linux |", "| --- | --- | --- | --- |"]
    for row in fixes:
        reasons = ["、".join(t[3] for t in report["tasks"] if t[0] == row[0] and t[2] == HANDLING["fix"][0])
                   for report in reports.values()]
        lines.append(md_row([f"`{row[0]}`", *(r or "—" for r in reasons)]))
    lines += ["", "### 未对齐 API 中的 SDK 与宿主记录", "",
              "同一 API 的其他模式可能已有一致结果。涉及外部来源不代表整个 API 需等待外部修复。", "",
              "| 涉及范围 | Windows | macOS | Linux |", "| --- | ---: | ---: | ---: |"]
    for group in zip(*(r["overlap"] for r in reports.values()), strict=True):
        lines.append(md_row([group[0][0], *(str(r[1]) for r in group)]))
    lines += ["", "## 全部 API 的对照与限制来源", "",
              "按平台内涉及的 API 去重，来源可重叠。桥接对齐的记录仅证明相应调用，整项结论另计。", "",
              "| 范围 | Windows | macOS | Linux |", "| --- | ---: | ---: | ---: |",
              md_row(["有 C++ 直调一致记录", *(str(r["matched"]) for r in reports.values())])]
    for group in zip(*(r["limits"] for r in reports.values()), strict=True):
        lines.append(md_row([group[0][0], *(str(r[1]) for r in group)]))
    lines += ["", "## 逐项复核", "",
              "| API | Windows | macOS | Linux | 形参数 | SDK 行 | Windows 限制来源 | macOS 限制来源 | Linux 限制来源 | Windows 处理性质 | macOS 处理性质 | Linux 处理性质 |",
              "| --- | --- | --- | --- | ---: | ---: | --- | --- | --- | --- | --- | --- |"]
    lines += [md_row([f"`{row[0]}`", *map(str, row[1:])]) for row in rows]
    return "\n".join(lines) + "\n", rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", choices=PLATFORMS, help="Export one workbook, refreshing the comparison")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="Validate ledgers and compare Markdown without writing")
    mode.add_argument("--markdown-only", action="store_true", help="Skip Excel export")
    args = parser.parse_args()
    header = SDK / "sdk/reaper_plugin_functions.h"
    registry = inventory(header)
    declarations = sdk_declarations(header.read_text(encoding="utf-8"))
    commit = json.loads((SDK / "source.json").read_bytes())["commit"]
    documents, reports = {}, {}
    for platform in PLATFORMS:
        path = DOCS / f"{platform}.json"
        data = json.loads(path.read_bytes(), object_pairs_hook=unique_keys)
        validate(data, platform, registry, commit)
        report = reports[platform] = workbook(data, registry, declarations)
        documents[path.with_suffix(".md")] = markdown(data, report)
        print(f"{platform}: {len(registry)} APIs, {len(report['params'])} parameters, "
              f"{report['matched']} with matching C++ evidence, "
              f"{len(report['history'])} records, " + ", ".join(
                  f"{s}={n}" for s, (_, n) in zip(REVIEW_STATUS, report["counts"])))
    documents[DOCS / "comparison.md"], rows = comparison(reports)
    versions = [r["platform"] + " " + r["version"] + " / " + r["host"] for r in reports.values()]
    exports = [dict(r, comparison=rows, versions=versions) for name, r in reports.items()
               if not args.platform or name == args.platform]
    if args.check:
        stale = [path.name for path, text in documents.items()
                 if not path.exists() or path.read_text(encoding="utf-8") != text]
        if stale:
            parser.error("Regenerate stale reports: " + ", ".join(stale))
        return
    if not args.markdown_only:
        OUTPUT.mkdir(parents=True, exist_ok=True)
        subprocess.run(["node", Path(__file__).with_name("native_validation_xlsx.mjs"), OUTPUT],
                       input=json.dumps(exports, ensure_ascii=False).encode("utf-8"), check=True)
    for path, text in documents.items():
        path.write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as exc:
        sys.exit(f"Native validation: {exc}")
