"""Common utilities for configuration matrix testing."""

from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]


def test_matrix():
    """Enumerate valid mode-specific configurations."""

    for mode in range(37):
        base = {"Z80_TEST_8_3_MODE": mode}

        if mode == 10:
            for sub in range(1, 4):
                yield base | {"TEST_8_8_SUBTEST": sub}

        elif mode == 18:
            for fault in range(8):
                yield base | {"CPM18_FAULT_CASE": fault}

        elif mode == 31:
            for sub in range(1, 4):
                yield base | {"RAW31_SUBTEST": sub}

        elif mode == 34:
            for sub in range(1, 5):
                config = base | {"RAW34_SUBTEST": sub}

                if sub == 2:
                    for recovery in (0, 1):
                        yield config | {
                            "M342_RECOVERY_ONLY": recovery
                        }

                elif sub == 3:
                    for size in (128, 256):
                        yield config | {
                            "M343_SECTOR_SIZE": size
                        }

                else:
                    yield config

        elif mode == 35:
            for sub in range(1, 7):
                config = base | {"XS35_SUBTEST": sub}

                if sub == 6:
                    for fault in (0, 1):
                        yield config | {
                            "M356_DOUBLE_FAULT": fault
                        }
                else:
                    yield config

        else:
            yield base


def configure_header(source, config):
    """Modify a header copy without changing the original.

    Require exactly one definition for each parameter.
    This prevents silent failures when the configuration
    file structure changes.
    """

    for name, value in config.items():
        pattern = (
            rf"(?m)^([ \t]*#[ \t]*define[ \t]+"
            rf"{re.escape(name)}[ \t]+)[^\r\n]+"
        )

        source, count = re.subn(
            pattern,
            lambda m: m.group(1) + str(value),
            source,
        )

        if count != 1:
            raise ValueError(
                f"{name}: expected one definition, "
                f"found {count}"
            )

    return source


def get_compiler(cache_path):
    """Use the compiler selected by CMake."""

    cache = Path(cache_path).read_text(encoding="utf-8")

    match = re.search(
        r"(?m)^CMAKE_C_COMPILER:[^=]+=(.+)$",
        cache,
    )

    if not match:
        raise RuntimeError("CMAKE_C_COMPILER not found")

    compiler = Path(match.group(1).strip())

    if not compiler.is_file():
        raise FileNotFoundError(compiler)

    return compiler


def preprocess(compiler, source, include_dir, definitions=()):
    """Return actual macro definitions produced by GCC."""

    command = [
        str(compiler),
        "-E",
        "-dM",
        "-x", "c",
        "-I", str(include_dir),
    ]

    command.extend(f"-D{item}" for item in definitions)
    command.append(str(source))

    result = subprocess.run(
        command,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=True,
    )

    macros = {}

    for line in result.stdout.splitlines():
        match = re.fullmatch(
            r"#define\s+(\w+)\s+(.+)", line
        )

        if match:
            macros[match.group(1)] = match.group(2).strip()

    return macros
