"""Join REAPER host execution reports with the versioned SDK registry for release review."""
import argparse
import json
from pathlib import Path
import re


def load_report(path, *, accept_partial=False):
    data = path.read_bytes()
    text = data.decode("utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig", errors="replace")
    for line in reversed(text.splitlines()):
        if line.startswith("{"):
            report = json.loads(line)
            if report.get("completedCalls") and report.get("sdk"):
                if report.get("projectChanged") and not report.get("error"):
                    return report
                if accept_partial and report.get("error"):
                    return report
            break
    raise ValueError(f"No successful SDK execution report in {path}")


def merge_case_runs(registry, baseline, paths):
    """Merge verified contracts while retaining the host and binary of each execution."""
    entries = registry["apis"]
    rows = baseline["apis"]
    if entries.keys() != rows.keys() or any(e["signature"] != rows[name]["signature"] for name, e in entries.items()):
        raise ValueError("The baseline has different SDK declarations")
    for name, entry in entries.items():
        rows[name].update(contract=entry.get("constraint"), extraGrant=entry.get("extraGrant",0),
                          parameters=entry["parameters"], sdkLine=entry["sdkLine"])
    for path in paths:
        text = path.read_bytes().decode("utf-8-sig")
        records = [line for line in text.splitlines() if line.startswith("{")]
        if not records:
            raise ValueError(f"No focused REAPER case report in {path}")
        report = json.loads(records[-1])
        host, digest = report["host"], report["extensionSha256"]
        if host not in baseline["platforms"] or not re.fullmatch(r"[0-9a-f]{64}",digest):
            raise ValueError(f"Unknown host or invalid extension hash in {path}")
        for case in report["cases"]:
            mode, status = case["mode"], case["status"]
            if mode not in {"call","run"} or status not in {"pass","fail","blocked"}:
                raise ValueError(f"Invalid case outcome in {path}")
            if status != "pass":
                for name in case.get("targets", []):
                    row = rows[name]["hosts"][host]
                    row.setdefault("caseLimitations",[]).append({
                        "case":case["name"],"mode":mode,"status":status,"detail":case["error"],
                        "extensionSha256":digest})
                continue
            for operation in case["operations"]:
                row = rows[operation["api"]]["hosts"][host]
                row[mode+"Returned"] = True
                row.setdefault("verifiedCases",[]).append({
                    "case":case["name"],"mode":mode,"args":operation["args"],"return":operation["result"],
                    "effect":case["signal"],"observed":case["observed"],"extensionSha256":digest,
                })
        baseline["fixtureResults"][host].setdefault("focusedRuns",[]).append({
            "extensionSha256":digest,
            "passes":sum(case["status"]=="pass" for case in report["cases"]),
            "failures":sum(case["status"]=="fail" for case in report["cases"]),
            "blocked":sum(case["status"]=="blocked" for case in report["cases"]),
        })
    for host, platform in baseline["platforms"].items():
        results = [row["hosts"][host] for row in rows.values()]
        for result in results:
            succeeded = {(case["case"],case["mode"]) for case in result.get("verifiedCases",[])}
            unresolved = {
                (case["case"],case["mode"]):case for case in result.get("caseLimitations",[])
                if (case["case"],case["mode"]) not in succeeded
            }
            if unresolved:
                result["caseLimitations"] = list(unresolved.values())
            else:
                result.pop("caseLimitations",None)
        platform.update(
            call=sum(result["callReturned"] for result in results),
            run=sum(result["runReturned"] for result in results),
            either=sum(result["callReturned"] or result["runReturned"] for result in results),
            both=sum(result["callReturned"] and result["runReturned"] for result in results),
        )
    baseline["scope"] = ("Cumulative REAPER host execution. Baseline and focused records retain their separate extension hashes. "
                         "Each result applies to the exercised SDK arguments and conditions.")
    return baseline


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inventory", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("reports", nargs="*", type=Path)
    parser.add_argument("--legacy", nargs="+", type=Path, default=[])
    parser.add_argument("--partial", nargs="+", type=Path, default=[])
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--cases", nargs="+", type=Path, default=[])
    args = parser.parse_args()
    registry = json.loads(args.inventory.read_bytes())
    if args.baseline:
        if args.reports or args.partial or args.legacy or not args.cases:
            parser.error("A baseline merge requires --cases only")
        baseline = json.loads(args.baseline.read_bytes())
        result = merge_case_runs(registry, baseline, args.cases)
        args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
        print(json.dumps(result["platforms"],ensure_ascii=False))
        return
    if not args.reports or args.cases:
        parser.error("Provide host reports or use --baseline with --cases")
    entries = registry["apis"]
    observations = {name:{} for name in entries}
    platforms = {}
    fixture_results = {}
    merged = {}
    for path in [*args.reports, *args.partial]:
        report = load_report(path, accept_partial=path in args.partial)
        host = report["host"]
        if report["sdk"]["available"] + len(report["sdk"]["unavailable"]) + report["sdk"]["excluded"] != len(entries):
            raise ValueError(f"Incomplete inventory in {path}")
        called = set(report["completedCalls"]["call"])
        ran = set(report["completedCalls"]["run"])
        compared = set(report.get("readbacks",[]))
        if not compared <= called & ran or (called | ran) - entries.keys():
            raise ValueError(f"Execution accounting mismatch in {path}")
        if host not in merged:
            merged[host] = dict(report=report, call=set(), run=set(), compared=set(), discrepancies={}, scenarios={},
                                effects_after_timeout=[], interrupted=[])
        coverage = merged[host]
        if report["sdk"] != coverage["report"]["sdk"]:
            raise ValueError(f"Host inventory changed between runs in {path}")
        previous_digest = coverage["report"].get("extensionSha256")
        current_digest = report.get("extensionSha256")
        if previous_digest and current_digest and current_digest != previous_digest:
            raise ValueError(f"Host plugin changed between runs in {path}")
        if current_digest:
            coverage["report"]["extensionSha256"] = current_digest
        coverage["call"].update(called)
        coverage["run"].update(ran)
        coverage["compared"].update(compared)
        coverage["discrepancies"].update(report.get("discrepancies",{}))
        for mode, scenarios in report.get("verifiedScenarios",{}).items():
            coverage["scenarios"].setdefault(mode,set()).update(scenarios)
        coverage["effects_after_timeout"].extend(report.get("effectsAfterTimeout",[]))
        if report.get("error"):
            coverage["interrupted"].append(report["error"])
    for host, coverage in merged.items():
        report = coverage["report"]
        called, ran = coverage["call"], coverage["run"]
        compared, discrepancies = coverage["compared"], coverage["discrepancies"]
        platforms[host] = {"registered":registry["registered"], "available":report["sdk"]["available"],
                           "call":len(called), "run":len(ran), "either":len(called | ran),
                           "both":len(called & ran), "matchingReadbacks":len(compared), "discrepancies":discrepancies}
        fixture_results[host] = {key:report[key] for key in
                                 ("takeMarker","undoTimestamp","hostFiles","deviceReadbacks","dialogs",
                                  "extensionSha256") if key in report}
        fixture_results[host]["verifiedScenarios"] = {
            mode:sorted(scenarios) for mode,scenarios in coverage["scenarios"].items()
        }
        if coverage["effects_after_timeout"]:
            fixture_results[host]["effectsAfterTimeout"] = coverage["effects_after_timeout"]
        if coverage["interrupted"]:
            fixture_results[host]["interruptedRuns"] = coverage["interrupted"]
        timeout_effects = {}
        for effect in coverage["effects_after_timeout"]:
            timeout_effects.setdefault(effect["api"], []).append(effect)
        for name in entries:
            observations[name][host] = {"available":name not in report["sdk"]["unavailable"] and entries[name]["reason"] is None,
                                        "callReturned":name in called, "runReturned":name in ran,
                                        "matchingReadback":name in compared}
            if name in discrepancies:
                observations[name][host]["discrepancy"]=discrepancies[name]
            if name in timeout_effects:
                observations[name][host]["effectsAfterTimeout"] = timeout_effects[name]
    rows = {name:{"signature":entry["signature"], "sdkLine":entry["sdkLine"],
                  "contract":entry.get("constraint"), "extraGrant":entry.get("extraGrant",0),
                  "parameters":entry["parameters"],"hosts":observations[name]}
            for name,entry in entries.items()}
    result = {"scope":"Successful SDK returns from the instrumented Web fixture. A return or matching readback only covers the arguments exercised.",
              "platforms":platforms,"fixtureResults":fixture_results,"apis":rows}
    for path in args.legacy:
        for line in reversed(path.read_bytes().replace(b"\x00",b"").decode("utf-8-sig",errors="replace").splitlines()):
            if line.startswith("{"):
                legacy = json.loads(line)
                if legacy.get("ordinaryOpenDockUndockClose")!=2 or legacy.get("jsfxOpenEditUndoRedoClose")!=2:
                    raise ValueError(f"Incomplete legacy compatibility run in {path}")
                fixture_results[legacy["host"]]["legacyCompatibility"] = legacy
                break
        else:
            raise ValueError(f"No legacy compatibility result in {path}")
    args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(platforms,ensure_ascii=False))


if __name__ == "__main__":
    main()
