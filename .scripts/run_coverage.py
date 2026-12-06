#!/usr/bin/env python3
"""
UEToolkit 插件 C++ (Clang llvm-cov) 与 Python 工具链 (Tools/Excel) 代码覆盖率采集脚本。

工作流：
1. C++ 覆盖率（--mode cpp / all）：
   - 通过环境变量 UE_ENABLE_COVERAGE=1 仅对工程与插件模块注入源码覆盖率插桩（不重编引擎）；
   - 运行 13 前缀全量 UE Automation 测试并收集 LLVM_PROFILE_FILE 生成的 .profraw；
   - 使用 llvm-profdata 与 llvm-cov 汇总 Plugins/ 生产代码（排除 Intermediate 与 Private/Tests）
     的行/函数/区域/分支覆盖率，产出 JSON、LCOV 与 Markdown 报表；
   - 默认在采样完成后自动恢复无插桩 Development 编译产物，避免常规运行残留 default.profraw。
2. Python 覆盖率（--mode python / all）：
   - 基于 Python 标准库 trace 与 dis 统计 Tools/Excel/Tests 对 Tools/Excel/Script 的真实行覆盖率，
     产出 JSON、LCOV 与 Markdown 报表，零三方依赖。
"""

from __future__ import annotations

import argparse
import dis
import json
import os
import platform
import shutil
import subprocess
import sys
import trace
import types
import unittest
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Any

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR) if os.path.basename(SCRIPT_DIR) == ".scripts" else SCRIPT_DIR

if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from run_automation_tests import (  # noqa: E402
    REGRESSION_PREFIXES,
    build_command,
    check_declared_vs_executed,
    parse_log,
    platform_name,
    print_case_report,
    resolve_editor_command,
)
from verify_install import find_uproject, resolve_engine  # noqa: E402


@dataclass
class MetricCounter:
    """
    覆盖率计数聚合单元（已覆盖数 / 总数）。

    Attributes:
        covered: 已覆盖数量。
        count: 总数量。
    """

    covered: int = 0
    count: int = 0

    def add(self, covered: int, count: int) -> None:
        """
        累加覆盖计数与总数。

        Args:
            covered: 新增已覆盖数。
            count: 新增总数。
        """
        self.covered += covered
        self.count += count

    @property
    def percent(self) -> float:
        """
        计算覆盖率百分比（总数为 0 时返回 100.0）。

        Returns:
            百分比浮点数。
        """
        if self.count == 0:
            return 100.0
        return (self.covered * 100.0) / self.count


@dataclass
class CoverageTotals:
    """
    插件或全仓的多维覆盖率汇总。

    Attributes:
        lines: 行覆盖率计数。
        functions: 函数覆盖率计数。
        regions: 区域覆盖率计数。
        branches: 分支覆盖率计数。
        files: 纳入统计的源码文件数。
    """

    lines: MetricCounter
    functions: MetricCounter
    regions: MetricCounter
    branches: MetricCounter
    files: int = 0

    @classmethod
    def empty(cls) -> CoverageTotals:
        """
        构造零初始化的多维覆盖率对象。

        Returns:
            空的 CoverageTotals 实例。
        """
        return cls(
            lines=MetricCounter(),
            functions=MetricCounter(),
            regions=MetricCounter(),
            branches=MetricCounter(),
            files=0,
        )


def resolve_llvm_tool(tool_name: str) -> list[str]:
    """
    定位当前平台可用的 llvm-profdata / llvm-cov 命令前缀。

    Args:
        tool_name: LLVM 工具名，如 llvm-profdata 或 llvm-cov。

    Returns:
        可直接拼接子参数执行的命令前缀列表。
    """
    if platform.system() == "Darwin" and shutil.which("xcrun"):
        return ["xcrun", tool_name]
    resolved = shutil.which(tool_name)
    if resolved:
        return [resolved]
    raise FileNotFoundError(f"未找到 {tool_name}，请确认已安装 Clang/LLVM 工具链。")


def read_ue_minor_version(engine_root: str) -> int:
    """
    从引擎 Build.version 读取 UE 次版本号。

    Args:
        engine_root: UE 引擎根目录路径。

    Returns:
        次版本号整数，读取失败时默认返回 8。
    """
    version_file = Path(engine_root) / "Engine" / "Build" / "Build.version"
    try:
        data = json.loads(version_file.read_text(encoding="utf-8"))
        return int(data.get("MinorVersion", 8))
    except (OSError, ValueError, TypeError):
        return 8


def build_editor_target(
    engine_root: str,
    uproject_path: str,
    target_platform: str,
    enable_coverage: bool,
    log_path: Path,
) -> bool:
    """
    调用引擎构建脚本编译 UEToolkitEditor Development 目标。

    Args:
        engine_root: UE 引擎根目录。
        uproject_path: 目标 .uproject 文件路径。
        target_platform: 目标平台目录名（Mac / Linux / Win64）。
        enable_coverage: 是否通过 UE_ENABLE_COVERAGE=1 启用覆盖率插桩。
        log_path: 编译日志输出路径。

    Returns:
        编译成功且退出码为 0 返回 True，否则返回 False。
    """
    if target_platform == "Mac":
        build_script = str(Path(engine_root) / "Engine" / "Build" / "BatchFiles" / "Mac" / "Build.sh")
    elif target_platform == "Linux":
        build_script = str(Path(engine_root) / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh")
    else:
        build_script = str(Path(engine_root) / "Engine" / "Build" / "BatchFiles" / "Build.bat")

    minor_version = read_ue_minor_version(engine_root)
    command = [
        build_script,
        "UEToolkitEditor",
        target_platform,
        "Development",
        f"-project={uproject_path}",
    ]
    if minor_version >= 4:
        command.append("-NoUBA")
    command.extend(["-NoTrace", "-WaitMutex"])

    env = os.environ.copy()
    if enable_coverage:
        env["UE_ENABLE_COVERAGE"] = "1"
    else:
        env.pop("UE_ENABLE_COVERAGE", None)

    log_path.parent.mkdir(parents=True, exist_ok=True)
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        completed = subprocess.run(
            command,
            cwd=os.path.dirname(uproject_path),
            env=env,
            stdout=log_file,
            stderr=subprocess.STDOUT,
            check=False,
        )
    return completed.returncode == 0


def discover_plugin_binaries(project_root: Path, target_platform: str) -> list[Path]:
    """
    扫描所有插件编译生成的动态库路径。

    Args:
        project_root: UE 工程根目录。
        target_platform: 平台目录名（Mac / Linux / Win64）。

    Returns:
        排序后的插件二进制路径列表。
    """
    if target_platform == "Mac":
        pattern = "*/Binaries/Mac/*UnrealEditor-*.dylib"
    elif target_platform == "Linux":
        pattern = "*/Binaries/Linux/*UnrealEditor-*.so"
    else:
        pattern = "*/Binaries/Win64/UnrealEditor-*.dll"
    plugins_dir = project_root / "Plugins"
    binaries = sorted(plugins_dir.glob(pattern))
    return [path for path in binaries if path.is_file()]


def _is_benchmark_test(test_path: str) -> bool:
    """
    判断自动化用例路径是否属于受插桩开销影响的性能微基准用例。

    Args:
        test_path: 自动化测试用例全路径。

    Returns:
        属于性能基准用例返回 True，否则返回 False。
    """
    lowered = test_path.lower()
    return ".benchmark." in lowered or ".perf." in lowered or lowered.endswith(".perf")


def filter_binaries_with_covmap(
    llvm_cov_cmd: list[str],
    profdata_path: Path,
    candidates: list[Path],
) -> list[Path]:
    """
    过滤出包含有效 LLVM 覆盖率映射段的二进制文件。

    Args:
        llvm_cov_cmd: llvm-cov 命令前缀。
        profdata_path: 合并后的 .profdata 路径。
        candidates: 候选动态库路径列表。

    Returns:
        确认携带覆盖率映射的二进制列表。
    """
    valid: list[Path] = []
    for binary in candidates:
        probe = subprocess.run(
            [*llvm_cov_cmd, "export", "--summary-only", f"--instr-profile={profdata_path}", str(binary)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        if probe.returncode == 0:
            valid.append(binary)
    return valid


def _extract_plugin_name(file_path: str, plugins_root: Path) -> str | None:
    """
    从源码绝对路径中提取所属插件名称，排除 Intermediate 与 Private/Tests 目录。

    Args:
        file_path: llvm-cov 报告中的源码路径。
        plugins_root: 仓库 Plugins 根目录。

    Returns:
        插件目录名；非生产插件源码返回 None。
    """
    try:
        resolved = Path(file_path).resolve()
        rel = resolved.relative_to(plugins_root.resolve())
    except ValueError:
        return None

    parts = rel.parts
    if len(parts) < 2:
        return None
    if "Intermediate" in parts:
        return None
    for index in range(len(parts) - 1):
        if parts[index] == "Private" and parts[index + 1] == "Tests":
            return None
    plugin_name = parts[0]
    if plugin_name == "GameDataSamples":
        if "Generated" in parts:
            return "GameDataSamples (Generated)"
        return "GameDataSamples (Handwritten)"
    return plugin_name


def aggregate_cpp_summary(
    summary_payload: dict[str, Any],
    plugins_root: Path,
) -> tuple[dict[str, CoverageTotals], CoverageTotals]:
    """
    按插件维度汇总 llvm-cov export --summary-only JSON 结果。

    Args:
        summary_payload: llvm-cov 导出的 JSON 字典。
        plugins_root: 仓库 Plugins 根目录。

    Returns:
        二元组 (各插件覆盖率映射, 全插件合计覆盖率)。
    """
    per_plugin: dict[str, CoverageTotals] = {}
    overall = CoverageTotals.empty()

    data_entries = summary_payload.get("data", [])
    for entry in data_entries:
        for file_entry in entry.get("files", []):
            filename = str(file_entry.get("filename", ""))
            plugin_name = _extract_plugin_name(filename, plugins_root)
            if plugin_name is None:
                continue
            summary = file_entry.get("summary", {})
            lines = summary.get("lines", {})
            functions = summary.get("functions", {})
            regions = summary.get("regions", {})
            branches = summary.get("branches", {})

            bucket = per_plugin.setdefault(plugin_name, CoverageTotals.empty())
            bucket.files += 1
            bucket.lines.add(int(lines.get("covered", 0)), int(lines.get("count", 0)))
            bucket.functions.add(int(functions.get("covered", 0)), int(functions.get("count", 0)))
            bucket.regions.add(int(regions.get("covered", 0)), int(regions.get("count", 0)))
            bucket.branches.add(int(branches.get("covered", 0)), int(branches.get("count", 0)))

            overall.files += 1
            overall.lines.add(int(lines.get("covered", 0)), int(lines.get("count", 0)))
            overall.functions.add(int(functions.get("covered", 0)), int(functions.get("count", 0)))
            overall.regions.add(int(regions.get("covered", 0)), int(regions.get("count", 0)))
            overall.branches.add(int(branches.get("covered", 0)), int(branches.get("count", 0)))

    return dict(sorted(per_plugin.items())), overall


def run_cpp_coverage(
    project_root: Path,
    uproject_path: str,
    engine_root: str,
    output_dir: Path,
    skip_build: bool,
    keep_instrumented: bool,
    timeout_minutes: int,
) -> tuple[bool, dict[str, CoverageTotals], CoverageTotals]:
    """
    执行 C++ UE 插件覆盖率全链路采集并导出 JSON 与 LCOV 产物。

    Args:
        project_root: UE 工程根目录。
        uproject_path: .uproject 文件路径。
        engine_root: UE 引擎根目录。
        output_dir: 本次覆盖率报告输出目录。
        skip_build: 是否跳过插桩编译。
        keep_instrumented: 是否保留插桩产物不回滚为常规 Development 编译。
        timeout_minutes: 自动化测试超时分钟数。

    Returns:
        三元组 (执行成功标志, 各插件覆盖率映射, 全插件合计覆盖率)。
    """
    target_platform = platform_name()
    editor = resolve_editor_command(engine_root, target_platform)
    if editor is None:
        print(f"[错误] 未找到 {target_platform} Editor 可执行文件: {engine_root}", file=sys.stderr)
        return False, {}, CoverageTotals.empty()

    llvm_profdata_cmd = resolve_llvm_tool("llvm-profdata")
    llvm_cov_cmd = resolve_llvm_tool("llvm-cov")

    output_dir.mkdir(parents=True, exist_ok=True)
    raw_dir = output_dir / "raw"
    if raw_dir.exists():
        shutil.rmtree(raw_dir)
    raw_dir.mkdir(parents=True, exist_ok=True)

    if not skip_build:
        print("==> [C++] 使用 UE_ENABLE_COVERAGE=1 编译插桩版 UEToolkitEditor")
        if not build_editor_target(
            engine_root,
            uproject_path,
            target_platform,
            enable_coverage=True,
            log_path=output_dir / "build_instrumented.log",
        ):
            print(f"[失败] 插桩编译失败，见 {output_dir / 'build_instrumented.log'}", file=sys.stderr)
            return False, {}, CoverageTotals.empty()

    targets = list(REGRESSION_PREFIXES)
    command = build_command(editor, uproject_path, targets)
    test_log_path = output_dir / "cpp_tests.log"
    run_env = os.environ.copy()
    profile_pattern = "uetoolkit_%p_%m_%c.profraw" if target_platform in ("Mac", "Linux") else "uetoolkit_%p_%m.profraw"
    run_env["LLVM_PROFILE_FILE"] = str(raw_dir / profile_pattern)

    print("==> [C++] 运行 13 前缀全量 UE Automation 测试并采集 .profraw")
    timeout_seconds = max(60, timeout_minutes * 60)
    with test_log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        completed = subprocess.run(
            command,
            cwd=str(project_root),
            env=run_env,
            stdout=log_file,
            stderr=subprocess.STDOUT,
            timeout=timeout_seconds,
            check=False,
        )

    results, completed_ok = parse_log(str(test_log_path))
    _covered, missing, _failed = print_case_report(targets, results)
    declaration_ok = check_declared_vs_executed(str(project_root), results)
    log_text = test_log_path.read_text(encoding="utf-8", errors="replace") if test_log_path.is_file() else ""
    session_finished = completed_ok or ("TEST COMPLETE. EXIT CODE:" in log_text)
    functional_failures = sorted(path for path, ok in results.items() if not ok and not _is_benchmark_test(path))
    benchmark_failures = sorted(path for path, ok in results.items() if not ok and _is_benchmark_test(path))
    if benchmark_failures:
        print(
            f"[注意] 插桩模式下 {len(benchmark_failures)} 条性能微基准用例超预算"
            f"（以无插桩 ci_local.sh 为准）: {', '.join(benchmark_failures)}"
        )
    tests_ok = session_finished and missing == 0 and declaration_ok and len(functional_failures) == 0
    if not tests_ok:
        print(f"[失败] 功能自动化测试未全绿，见 {test_log_path} (rc={completed.returncode})", file=sys.stderr)

    profraw_files = sorted(raw_dir.glob("*.profraw"))
    if not profraw_files:
        print(f"[失败] 未在 {raw_dir} 生成任何 .profraw 文件", file=sys.stderr)
        return False, {}, CoverageTotals.empty()

    profdata_path = output_dir / "merged.profdata"
    print(f"==> [C++] 合并 {len(profraw_files)} 份 .profraw 为 {profdata_path.name}")
    merge_res = subprocess.run(
        [*llvm_profdata_cmd, "merge", "-sparse", *[str(p) for p in profraw_files], "-o", str(profdata_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if merge_res.returncode != 0:
        print(f"[失败] llvm-profdata 合并失败:\n{merge_res.stderr}", file=sys.stderr)
        return False, {}, CoverageTotals.empty()

    candidates = discover_plugin_binaries(project_root, target_platform)
    valid_binaries = filter_binaries_with_covmap(llvm_cov_cmd, profdata_path, candidates)
    if not valid_binaries:
        print("[失败] 未发现携带 LLVM 覆盖率映射的插件动态库", file=sys.stderr)
        return False, {}, CoverageTotals.empty()

    object_args = [str(valid_binaries[0])]
    for extra in valid_binaries[1:]:
        object_args.extend(["--object", str(extra)])

    ignore_regex = r".*/(Intermediate|Private/Tests|Engine)/.*"
    plugins_root = project_root / "Plugins"

    print(f"==> [C++] 导出 {len(valid_binaries)} 个插件模块的覆盖率汇总与 LCOV")
    summary_proc = subprocess.run(
        [
            *llvm_cov_cmd,
            "export",
            "--summary-only",
            f"--instr-profile={profdata_path}",
            f"--ignore-filename-regex={ignore_regex}",
            *object_args,
            str(plugins_root),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if summary_proc.returncode != 0:
        print(f"[失败] llvm-cov summary 导出失败:\n{summary_proc.stderr}", file=sys.stderr)
        return False, {}, CoverageTotals.empty()

    summary_json_path = output_dir / "cpp_coverage_summary.json"
    summary_json_path.write_text(summary_proc.stdout, encoding="utf-8")
    summary_payload = json.loads(summary_proc.stdout)
    per_plugin, overall = aggregate_cpp_summary(summary_payload, plugins_root)

    lcov_proc = subprocess.run(
        [
            *llvm_cov_cmd,
            "export",
            "--format=lcov",
            f"--instr-profile={profdata_path}",
            f"--ignore-filename-regex={ignore_regex}",
            *object_args,
            str(plugins_root),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if lcov_proc.returncode == 0:
        (output_dir / "cpp_coverage.lcov").write_text(lcov_proc.stdout, encoding="utf-8")

    if not keep_instrumented:
        print("==> [C++] 恢复无插桩 Development 二进制产物")
        restored = build_editor_target(
            engine_root,
            uproject_path,
            target_platform,
            enable_coverage=False,
            log_path=output_dir / "build_restore.log",
        )
        if not restored:
            print(f"[警告] 恢复无插桩编译失败，见 {output_dir / 'build_restore.log'}", file=sys.stderr)
            return False, per_plugin, overall

    return tests_ok, per_plugin, overall


def _collect_code_lines(code_obj: types.CodeType, target: set[int]) -> None:
    """
    递归收集代码对象及其嵌套代码块中的所有可执行字节码行号。

    Args:
        code_obj: Python 编译后的代码对象。
        target: 接收可执行行号的集合。
    """
    for _offset, lineno in dis.findlinestarts(code_obj):
        if lineno is not None and lineno > 0:
            target.add(lineno)
    for const in code_obj.co_consts:
        if isinstance(const, types.CodeType):
            _collect_code_lines(const, target)


def collect_executable_python_lines(source_path: Path) -> set[int]:
    """
    编译单个 Python 源码文件并提取其全部可执行语句行号。

    Args:
        source_path: Python 源文件路径。

    Returns:
        1-based 可执行行号集合。
    """
    source_text = source_path.read_text(encoding="utf-8")
    code_obj = compile(source_text, str(source_path), "exec")
    lines: set[int] = set()
    _collect_code_lines(code_obj, lines)
    return lines


def run_python_coverage(
    project_root: Path,
    output_dir: Path,
) -> tuple[bool, dict[str, MetricCounter], MetricCounter]:
    """
    使用标准库 trace 统计 Tools/Excel/Tests 对 Tools/Excel/Script 的真实行覆盖率。

    Args:
        project_root: 仓库根目录。
        output_dir: 覆盖率输出目录。

    Returns:
        三元组 (单测全部通过标志, 单文件行覆盖映射, 汇总行覆盖计数)。
    """
    script_root = (project_root / "Tools" / "Excel" / "Script").resolve()
    tests_root = (project_root / "Tools" / "Excel" / "Tests").resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    print("==> [Python] 运行 Tools/Excel/Tests 并基于 stdlib trace 采集行覆盖率")
    tracer = trace.Trace(count=True, trace=False)
    test_result_holder: list[unittest.TestResult] = []
    tests_dir_str = str(tests_root)
    added_sys_path = tests_dir_str not in sys.path
    if added_sys_path:
        sys.path.insert(0, tests_dir_str)

    def _run_suite() -> None:
        loader = unittest.TestLoader()
        suite = unittest.TestSuite()
        for test_file in sorted(tests_root.glob("test_*.py")):
            if test_file.name in ("test_helpers.py", "test_benchmarks.py"):
                continue
            suite.addTests(loader.loadTestsFromName(test_file.stem))
        runner = unittest.TextTestRunner(verbosity=1)
        test_result_holder.append(runner.run(suite))

    try:
        tracer.runfunc(_run_suite)
    finally:
        if added_sys_path and tests_dir_str in sys.path:
            sys.path.remove(tests_dir_str)

    result = test_result_holder[0]
    counts = tracer.results().counts

    executed_by_file: dict[Path, dict[int, int]] = {}
    for (filename, lineno), hit_count in counts.items():
        try:
            resolved = Path(filename).resolve()
        except OSError:
            continue
        if script_root in resolved.parents:
            executed_by_file.setdefault(resolved, {})[lineno] = hit_count

    per_file: dict[str, MetricCounter] = {}
    total = MetricCounter()
    lcov_lines: list[str] = []

    for py_file in sorted(script_root.rglob("*.py")):
        resolved = py_file.resolve()
        rel_name = str(resolved.relative_to(project_root.resolve()))
        executable = sorted(collect_executable_python_lines(resolved))
        hits_map = executed_by_file.get(resolved, {})
        covered_count = sum(1 for line_no in executable if hits_map.get(line_no, 0) > 0)
        file_counter = MetricCounter(covered=covered_count, count=len(executable))
        per_file[rel_name] = file_counter
        total.add(file_counter.covered, file_counter.count)

        lcov_lines.append("TN:")
        lcov_lines.append(f"SF:{resolved}")
        for line_no in executable:
            lcov_lines.append(f"DA:{line_no},{hits_map.get(line_no, 0)}")
        lcov_lines.append(f"LF:{len(executable)}")
        lcov_lines.append(f"LH:{covered_count}")
        lcov_lines.append("end_of_record")

    (output_dir / "python_coverage.lcov").write_text("\n".join(lcov_lines) + "\n", encoding="utf-8")
    py_json = {
        "total": {"covered": total.covered, "count": total.count, "percent": round(total.percent, 2)},
        "files": {
            name: {"covered": counter.covered, "count": counter.count, "percent": round(counter.percent, 2)}
            for name, counter in per_file.items()
        },
    }
    (output_dir / "python_coverage_summary.json").write_text(
        json.dumps(py_json, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    return result.wasSuccessful(), per_file, total


def write_markdown_report(
    output_dir: Path,
    cpp_per_plugin: dict[str, CoverageTotals],
    cpp_overall: CoverageTotals,
    py_per_file: dict[str, MetricCounter],
    py_overall: MetricCounter,
) -> Path:
    """
    将 C++ 与 Python 覆盖率数据渲染为可读 Markdown 报表。

    Args:
        output_dir: 覆盖率输出目录。
        cpp_per_plugin: C++ 各插件覆盖率映射。
        cpp_overall: C++ 全插件汇总覆盖率。
        py_per_file: Python 各文件行覆盖率映射。
        py_overall: Python 总行覆盖率。

    Returns:
        生成的 Markdown 报表路径。
    """
    lines: list[str] = [
        "# UEToolkit 代码覆盖率报告",
        "",
        f"- 生成时间: `{datetime.now().strftime('%Y-%m-%d %H:%M:%S')}`",
        "- 统计口径: 仅统计生产源码（C++ 排除 `Intermediate/` 与 `Private/Tests/`；Python 仅统计 `Tools/Excel/Script/`）",
        "",
    ]

    if cpp_per_plugin:
        lines.extend([
            "## C++ 插件覆盖率 (Clang llvm-cov)",
            "",
            "| 插件 | 文件数 | 行覆盖率 | 函数覆盖率 | 区域覆盖率 | 分支覆盖率 |",
            "|---|---:|---:|---:|---:|---:|",
        ])
        for plugin_name, stats in cpp_per_plugin.items():
            lines.append(
                f"| `{plugin_name}` | {stats.files} | "
                f"{stats.lines.percent:.2f}% ({stats.lines.covered}/{stats.lines.count}) | "
                f"{stats.functions.percent:.2f}% ({stats.functions.covered}/{stats.functions.count}) | "
                f"{stats.regions.percent:.2f}% ({stats.regions.covered}/{stats.regions.count}) | "
                f"{stats.branches.percent:.2f}% ({stats.branches.covered}/{stats.branches.count}) |"
            )
        lines.append(
            f"| **总计** | **{cpp_overall.files}** | "
            f"**{cpp_overall.lines.percent:.2f}% ({cpp_overall.lines.covered}/{cpp_overall.lines.count})** | "
            f"**{cpp_overall.functions.percent:.2f}% ({cpp_overall.functions.covered}/{cpp_overall.functions.count})** | "
            f"**{cpp_overall.regions.percent:.2f}% ({cpp_overall.regions.covered}/{cpp_overall.regions.count})** | "
            f"**{cpp_overall.branches.percent:.2f}% ({cpp_overall.branches.covered}/{cpp_overall.branches.count})** |"
        )
        lines.append("")

    if py_per_file:
        lines.extend([
            "## Python 工具链覆盖率 (Tools/Excel/Script · stdlib trace)",
            "",
            "| 模块文件 | 行覆盖率 |",
            "|---|---:|",
        ])
        for file_name, counter in py_per_file.items():
            lines.append(f"| `{file_name}` | {counter.percent:.2f}% ({counter.covered}/{counter.count}) |")
        lines.append(f"| **总计** | **{py_overall.percent:.2f}% ({py_overall.covered}/{py_overall.count})** |")
        lines.append("")

    report_path = output_dir / "coverage_report.md"
    report_path.write_text("\n".join(lines), encoding="utf-8")
    return report_path


def main() -> int:
    """
    解析命令行参数并按所选模式执行代码覆盖率采集与门禁校验。

    Returns:
        进程退出码（0 表示成功且达标，非 0 表示失败或未达阈值）。
    """
    parser = argparse.ArgumentParser(description="采集 UEToolkit C++ (llvm-cov) 与 Python (trace) 代码覆盖率")
    parser.add_argument("--mode", choices=("all", "cpp", "python"), default="all", help="采集模式（默认 all）")
    parser.add_argument("--project", default=REPO_ROOT, help="UE 工程根目录（默认当前仓库）")
    parser.add_argument("--engine", default=None, help="UE 引擎根目录（默认自动探测）")
    parser.add_argument("--output", default=None, help="报告输出目录（默认 .memory/baseline/coverage_<时间戳>）")
    parser.add_argument("--skip-build", action="store_true", help="跳过插桩编译，复用当前插桩产物")
    parser.add_argument("--keep-instrumented", action="store_true", help="采集后保留插桩二进制，不自动恢复常规构建")
    parser.add_argument("--timeout", type=int, default=20, help="UE 自动化测试超时分钟数（默认 20）")
    parser.add_argument("--min-line", type=float, default=0.0, help="行覆盖率最低门禁百分比（默认 0.0 仅出报表）")
    parser.add_argument("--min-branch", type=float, default=0.0, help="C++ 分支覆盖率最低门禁百分比（默认 0.0 仅出报表）")
    args = parser.parse_args()

    project_root_str, uproject_path = find_uproject(args.project)
    if not project_root_str or not uproject_path:
        print(f"[错误] 未在 {args.project} 找到 *.uproject", file=sys.stderr)
        return 2

    project_root = Path(project_root_str).resolve()
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    output_dir = Path(args.output).resolve() if args.output else (project_root / ".memory" / "baseline" / f"coverage_{timestamp}")

    overall_ok = True
    cpp_per_plugin: dict[str, CoverageTotals] = {}
    cpp_overall = CoverageTotals.empty()
    py_per_file: dict[str, MetricCounter] = {}
    py_overall = MetricCounter()

    if args.mode in ("all", "cpp"):
        engine_root = resolve_engine(args.engine, uproject_path)
        if engine_root is None:
            print("[错误] 未找到 UE 引擎，请通过 --engine 或 UE_ENGINE_DIR 指定。", file=sys.stderr)
            return 2
        cpp_ok, cpp_per_plugin, cpp_overall = run_cpp_coverage(
            project_root=project_root,
            uproject_path=uproject_path,
            engine_root=engine_root,
            output_dir=output_dir,
            skip_build=args.skip_build,
            keep_instrumented=args.keep_instrumented,
            timeout_minutes=args.timeout,
        )
        overall_ok = overall_ok and cpp_ok
        if args.min_line > 0.0 and cpp_overall.lines.percent < args.min_line:
            print(f"[失败] C++ 行覆盖率 {cpp_overall.lines.percent:.2f}% 低于门禁 {args.min_line:.2f}%", file=sys.stderr)
            overall_ok = False
        if args.min_branch > 0.0 and cpp_overall.branches.percent < args.min_branch:
            print(f"[失败] C++ 分支覆盖率 {cpp_overall.branches.percent:.2f}% 低于门禁 {args.min_branch:.2f}%", file=sys.stderr)
            overall_ok = False

    if args.mode in ("all", "python"):
        py_ok, py_per_file, py_overall = run_python_coverage(project_root=project_root, output_dir=output_dir)
        overall_ok = overall_ok and py_ok
        if args.min_line > 0.0 and py_overall.percent < args.min_line:
            print(f"[失败] Python 行覆盖率 {py_overall.percent:.2f}% 低于门禁 {args.min_line:.2f}%", file=sys.stderr)
            overall_ok = False

    report_path = write_markdown_report(output_dir, cpp_per_plugin, cpp_overall, py_per_file, py_overall)
    print(f"==> 覆盖率报告已写入: {report_path}")
    print(report_path.read_text(encoding="utf-8"))
    return 0 if overall_ok else 1


if __name__ == "__main__":
    sys.exit(main())
