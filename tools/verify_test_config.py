"""Verify legacy and current feature selection equivalence."""

import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile

from test_config_common import (
    ROOT,
    test_matrix,
    configure_header,
    get_compiler,
    preprocess,
)


# Existing feature macros are evaluated directly from
# the baseline header, rather than reimplementing them.
EXISTING_MACROS = (
    "Z80_USE_REAL_FDC",
    "Z80_USE_BOOT_MONITOR",
    "Z80_USE_CPM_IO",
    "RAW_TEST_ENABLE_STATS",
    "RAW_TEST_ENABLE_FAULT",
    "RAW_TEST_ENABLE_RELEASE_FAULT",
    "RAW_TEST_ENABLE_DESTRUCTIVE_FAULT",
)


# Reference expressions from the original source files.
#
# Preserve independent guards even when their effects
# overlap. Their evaluation must not depend on the new
# feature-selection implementation.
LEGACY_CONDITIONS = {
    # pt_qmi_floppy.c
    "FLP_TEST_LIMIT_WRITE_LBA2001":
        "Z80_TEST_8_3_MODE == 24",

    "FLP_TEST_BLOCK_DESTRUCTIVE":
        "Z80_TEST_8_3_MODE == 31",

    "FLP_TEST_METADATA_GUARD":
        "Z80_TEST_8_3_MODE == 34 || "
        "Z80_TEST_8_3_MODE == 35",

    "FLP_TEST_ALLOW_LAST_SECTOR":
        "Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 3",

    # raw_service.c
    "RAW_TEST_REJECT_WRITE_COMMAND":
        "Z80_TEST_8_3_MODE == 28",

    "RAW_TEST_WRITE_INHIBITED":
        "(Z80_TEST_8_3_MODE == 34 && RAW34_SUBTEST == 1) || "
        "(Z80_TEST_8_3_MODE == 35 && "
        "(XS35_SUBTEST <= 2 || XS35_SUBTEST >= 5))",

    "RAW_TEST_LIMIT_WRITE_LAST_BLOCK":
        "Z80_TEST_8_3_MODE == 29 || "
        "Z80_TEST_8_3_MODE == 30 || "
        "Z80_TEST_8_3_MODE == 31 || "
        "Z80_TEST_8_3_MODE == 34 || "
        "Z80_TEST_8_3_MODE == 35",

    "RAW_TEST_BLOCK_DESTRUCTIVE":
        "Z80_TEST_8_3_MODE == 31 && RAW31_SUBTEST <= 2",

    # boot_monitor.c / boot_monitor.h
    "BOOT_MONITOR_TEST_ENABLE_XS":
        "Z80_TEST_8_3_MODE == 35",
}


FEATURES = EXISTING_MACROS + tuple(LEGACY_CONDITIONS)


def legacy_header(source):
    """Evaluate original source guards after configuration.

    The original source files evaluated these expressions
    after including the complete configuration header.
    Preserve that evaluation order in the reference.
    """

    lines = [source, ""]

    for name, condition in LEGACY_CONDITIONS.items():
        lines.extend([
            f"#if {condition}",
            f"#define {name} 1",
            "#else",
            f"#define {name} 0",
            "#endif",
        ])

    return "\n".join(lines) + "\n"


def git_show(revision, filename):
    return subprocess.check_output(
        ["git", "show", f"{revision}:{filename}"],
        cwd=ROOT,
    ).decode("utf-8-sig").replace("\r\n", "\n")


def compare(expected, actual):
    """Reject missing macros as well as incorrect values."""

    errors = []

    for name in FEATURES:
        old = expected.get(name)
        new = actual.get(name)

        if old not in ("0", "1") or new != old:
            errors.append(
                f"{name}: expected={old}, actual={new}"
            )

    return errors


def config_label(config):
    return " ".join(
        f"{name}={value}"
        for name, value in config.items()
    )


def main():
    parser = argparse.ArgumentParser()

    parser.add_argument("--baseline", required=True)
    parser.add_argument(
        "--cache",
        type=Path,
        default=ROOT / "build" / "CMakeCache.txt",
    )

    args = parser.parse_args()
    compiler = get_compiler(args.cache)

    baseline = subprocess.check_output(
        ["git", "rev-parse", args.baseline],
        cwd=ROOT,
        text=True,
    ).strip()

    config_path = ROOT / "test" / "z80_test_config.h"

    original_bytes = config_path.read_bytes()
    original_hash = hashlib.sha256(original_bytes).hexdigest()

    # Normalize line endings before generating temporary headers.
    # Preserve preprocessor line continuations on Windows.
    current = config_path.read_text(encoding="utf-8-sig")

    legacy = git_show(
        baseline,
        "test/z80_test_config.h",
    )

    cases = list(test_matrix())

    passed = 0
    failed = 0

    print(f"Baseline: {baseline}")
    print(f"Compiler: {compiler}")
    print(f"Test cases: {len(cases)}")
    print(f"Feature macros: {len(FEATURES)}")
    print(f"Original SHA256: {original_hash}")
    print()

    # All configuration changes are confined to temporary
    # copies. Never rewrite the project's active header.
    with tempfile.TemporaryDirectory(
        prefix="z80_config_"
    ) as directory:

        work = Path(directory)
        (work / "test").mkdir()

        for filename in (
            "z80_build_config.h",
            "z80_pio_config.h",
        ):
            shutil.copy2(ROOT / filename, work / filename)

        old_probe = work / "old_probe.c"
        new_probe = work / "new_probe.c"

        old_probe.write_text(
            '#include "legacy_config.h"\n',
            encoding="utf-8",
        )

        new_probe.write_text(
            '#include "z80_build_config.h"\n',
            encoding="utf-8",
        )

        for index, config in enumerate(cases, 1):

            label = config_label(config)

            try:
                old_config = configure_header(
                    legacy, config
                )

                new_config = configure_header(
                    current, config
                )

                (work / "legacy_config.h").write_text(
                    legacy_header(old_config),
                    encoding="utf-8",
                )

                (
                    work / "test" / "z80_test_config.h"
                ).write_text(
                    new_config,
                    encoding="utf-8",
                )

                expected = preprocess(
                    compiler, old_probe, work
                )

                actual = preprocess(
                    compiler, new_probe, work,
                    ("Z80_BUILD_TEST=1",),
                )

                errors = compare(expected, actual)

            except subprocess.CalledProcessError as exc:
                errors = [
                    f"Preprocessor failed: {exc.returncode}",
                    exc.stderr,
                ]

            if errors:
                failed += 1
                print(f"[{index:02d}] FAIL: {label}")

                for error in errors:
                    print(f"     {error}")

            else:
                passed += 1
                print(f"[{index:02d}] PASS: {label}")

        # Verify production configuration without any
        # test header being available.
        shutil.rmtree(work / "test")

        production_expected = {
            name: "0" for name in FEATURES
        }

        for name in (
            "Z80_USE_REAL_FDC",
            "Z80_USE_BOOT_MONITOR",
            "Z80_USE_CPM_IO",
        ):
            production_expected[name] = "1"

        try:
            production_actual = preprocess(
                compiler, new_probe, work,
                ("Z80_BUILD_TEST=0",),
            )

            production_errors = compare(
                production_expected,
                production_actual,
            )

        except subprocess.CalledProcessError as exc:
            production_errors = [exc.stderr]

        print()
        print(
            "Production configuration: "
            + ("FAIL" if production_errors else "PASS")
        )

        for error in production_errors:
            print(f"     {error}")

    unchanged = (
        config_path.read_bytes() == original_bytes
    )

    success = (
        failed == 0
        and not production_errors
        and unchanged
    )

    print()
    print("------ Configuration validation ------")
    print(f"Test cases : {len(cases)}")
    print(f"Passed     : {passed}")
    print(f"Failed     : {failed}")
    print(f"Comparisons: {len(cases) * len(FEATURES)}")
    print(
        "Production : "
        + ("FAIL" if production_errors else "PASS")
    )
    print(
        "Original header: "
        + ("UNCHANGED" if unchanged else "MODIFIED")
    )
    print("Overall    : " + ("PASS" if success else "FAIL"))

    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
