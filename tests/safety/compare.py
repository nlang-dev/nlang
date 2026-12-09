#!/usr/bin/env python3
# --==:: N Language. ::==--
# Module: N -> Tests -> Safety -> compare

import argparse
import datetime
import hashlib
import json
import platform
import re
import shutil
import subprocess
from pathlib import Path


def execute(command, log, timeout=120):
    try:
        result = subprocess.run(command, text=True, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as expired:
        stdout = (expired.stdout or b"").decode("utf-8", errors="replace")
        stderr = (expired.stderr or b"").decode("utf-8", errors="replace")
        result = subprocess.CompletedProcess(command, 124, stdout, stderr + "\nCompiler timeout\n")
    Path(str(log) + ".stdout").write_text(result.stdout)
    Path(str(log) + ".stderr").write_text(result.stderr)
    return {"command": command, "returncode": result.returncode,
            "stdout": result.stdout, "stderr": result.stderr}


def diagnostic_codes(stderr):
    codes = []
    for line in stderr.splitlines():
        try:
            diagnostic = json.loads(line)
        except json.JSONDecodeError:
            continue
        code = diagnostic.get("code")
        if diagnostic.get("level") == "error" and code:
            codes.append(code["code"])
    return sorted(set(codes))


def version(command):
    return subprocess.check_output(command, text=True).splitlines()[0]


def report(results):
    labels = {"error": "ошибка", "warning": "предупреждение", "none": "нет"}
    lines = ["# Внутреннее сравнение статической диагностики", "",
             "C++ компилируется в объектный файл, Rust проверяется с генерацией объекта; "
             "ни один из небезопасных примеров не исполняется. Нет sanitizer- или -Werror-подмены.", "",
             "ForwardCheck и ACEC запускаются независимо на одном N-исходнике. "
             "ACEC raw получает IR непосредственно из Codegen; ACEC SSA получает IR после "
             "компиляторного mem2reg и до Post-Processing. ACEC ничего не преобразует.", "",
             "`нет` означает отсутствие диагностики, а не доказательство безопасности. "
             "Предупреждение не блокирует сборку. N CLI — обычная сборка O4 + ACEC.", ""]
    for group, title in [("threat", "Негативные примеры"), ("safe", "Безопасные контроли"),
                         ("boundary", "Границы гарантий")]:
        lines += ["## " + title, "",
                  "| Пример | C++ O3 | Rust O3 | ForwardCheck | ACEC raw | ACEC SSA | N CLI |",
                  "|---|---|---|---|---|---|---|"]
        for case in results["cases"]:
            if case["group"] != group:
                continue
            probe = case.get("probe", {})
            rust = ", ".join(case["rust_codes"]) if case["rust"]["returncode"] else "компилируется"
            statuses = [labels.get(probe.get(stage, {}).get("status"), "сбой пробника")
                        for stage in ["forward", "acec_raw", "acec"]]
            cpp = "компилируется" if case["cpp"]["returncode"] == 0 else "ошибка"
            compiled = "отклонён" if case["nlang"]["returncode"] else "компилируется"
            if (case["nlang"]["returncode"] and "Error [7:" in case["nlang"]["stderr"] and
                    probe.get("forward", {}).get("status") != "error" and
                    probe.get("acec", {}).get("status") != "error"):
                compiled = "отклонён post-ACEC после O4"
            lines.append("| " + " | ".join([case["title"], cpp, rust, *statuses, compiled]) + " |")
        lines.append("")
    lines += ["## Уточнения", ""]
    for case in results["cases"]:
        if case["explanation"]:
            lines.append("- `" + case["id"] + "`: " + case["explanation"])
    lines += ["", "## Проверка воспроизводимости", "",
              "- В results.json сохранены команды, версии инструментов, SHA-256 исходников, "
              "полные stderr/stdout и числовые идентификаторы диагностик.",
              "- Статус и конкретный код каждой ожидаемой диагностики проверяются по cases.json.",
              "- Для каждого примера проверяется побайтовая неизменность IR после ACEC.",
              "- CTest фиксирует текущую матрицу, включая известные пропуски и ложную тревогу; "
              "пройденный тест с `none` не означает обнаружение угрозы.", ""]
    return "\n".join(lines)


def main():
    root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", type=Path, default=root / "build")
    parser.add_argument("--output", type=Path, default=root / ".playground" / "safety")
    parser.add_argument("--cpp", default="clang++")
    parser.add_argument("--rustc", default="rustc")
    arguments = parser.parse_args()
    executable_suffix = ".exe" if platform.system() == "Windows" else ""
    probe = (arguments.build_dir / ("nlang_safety_probe" + executable_suffix)).resolve()
    compiler = (arguments.build_dir / ("nlang" + executable_suffix)).resolve()
    cpp = shutil.which(arguments.cpp)
    rustc = shutil.which(arguments.rustc)
    if not cpp or not rustc or not probe.is_file() or not compiler.is_file():
        parser.error("Build nlang and nlang_safety_probe; install clang++ and rustc first")
    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    cases = json.loads((root / "tests/safety/cases.json").read_text())
    results = {"timestamp": datetime.datetime.now(datetime.timezone.utc).isoformat(),
               "host": {"system": platform.system(), "architecture": platform.machine()},
               "versions": {"cpp": version([cpp, "--version"]),
                            "rust": version([rustc, "--version"]),
                            "nlang": version([str(compiler), "--version"])},
               "unsafe_programs_executed": False, "cases": [], "failures": []}
    for case in cases:
        source = root / "tests/safety" / case["id"]
        directory = output / case["id"]
        directory.mkdir(exist_ok=True)
        cpp_result = execute([cpp, "-std=c++20", "-O3", "-pthread", "-c", str(source / "case.cpp"),
                              "-o", str(directory / "cpp.o")], directory / "cpp")
        rust_result = execute([rustc, "--edition=2021", "-C", "opt-level=3", "--emit=obj",
                               "--error-format=json", "--crate-name", case["id"], str(source / "case.rs"),
                               "-o", str(directory / "rust.o")], directory / "rust")
        probe_result = execute([str(probe), str(source / "case.n"), case["forward"], case["acec"],
                                case["forward_code"], case["acec_code"]], directory / "probe")
        (directory / "nlang.ll").unlink(missing_ok=True)
        nlang_result = execute([str(compiler), "-O4", "--acec", "--emit-llvm", str(source / "case.n"),
                                "-o", str(directory / "nlang.ll")], directory / "nlang")
        nlang_messages = re.findall(r"^(Error|Warning) \[(\d+):(\d+):(\d+)\]", nlang_result["stderr"], re.MULTILINE)
        nlang_codes = [f"{int(stage)}:{int(section)}:{int(code)}" for _, stage, section, code in nlang_messages]
        nlang_status = "error" if nlang_result["returncode"] else "warning" if nlang_messages else "none"
        if nlang_status != case["cli_o4"] or (case["cli_o4_code"] != "-" and case["cli_o4_code"] not in nlang_codes):
            results["failures"].append(case["id"] + ": unexpected production O4 + ACEC result")
        if nlang_status == "error" and (directory / "nlang.ll").exists():
            results["failures"].append(case["id"] + ": emitted IR despite safety rejection")
        rust_codes = diagnostic_codes(rust_result["stderr"])
        expected_rust_error = bool(case["rust_errors"])
        if cpp_result["returncode"]:
            results["failures"].append(case["id"] + ": unexpected C++ compilation failure")
        if (rust_result["returncode"] != 0) != expected_rust_error or not set(case["rust_errors"]).issubset(rust_codes):
            results["failures"].append(case["id"] + ": unexpected Rust result or error code: " + repr(rust_codes))
        if probe_result["returncode"]:
            results["failures"].append(case["id"] + ": unexpected N analyzer result")
        try:
            probe_data = json.loads(probe_result["stdout"])
        except json.JSONDecodeError:
            probe_data = {}
            results["failures"].append(case["id"] + ": invalid probe output")
        if not probe_data.get("acec_read_only"):
            results["failures"].append(case["id"] + ": ACEC changed IR or did not complete")
        entry = {**case, "cpp": cpp_result, "rust": rust_result, "rust_codes": rust_codes,
                 "probe": probe_data, "probe_execution": probe_result, "nlang": nlang_result,
                 "source_sha256": {extension: hashlib.sha256((source / ("case." + extension)).read_bytes()).hexdigest()
                                   for extension in ["cpp", "rs", "n"]}}
        results["cases"].append(entry)
        print(case["id"] + ": Rust=" + (",".join(rust_codes) or "accepted") +
              ", ForwardCheck=" + probe_data.get("forward", {}).get("status", "failed") +
              ", ACEC=" + probe_data.get("acec", {}).get("status", "failed"), flush=True)
    (output / "results.json").write_text(json.dumps(results, ensure_ascii=False, indent=2) + "\n")
    (output / "results.md").write_text(report(results))
    print(f"\n{len(cases)} cases; {len(results['failures'])} mismatches; report: {output / 'results.md'}")
    for failure in results["failures"]:
        print(failure)
    return bool(results["failures"])


if __name__ == "__main__":
    raise SystemExit(main())
