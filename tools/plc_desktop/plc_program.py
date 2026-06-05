"""Simple text-based PLC program parser and executor."""

from __future__ import annotations

import ast
from dataclasses import dataclass

try:
    from plc_protocol import ANALOG_MAX_14BIT, CHANNEL_COUNT
except ModuleNotFoundError:  # pragma: no cover - package-style import fallback
    from .plc_protocol import ANALOG_MAX_14BIT, CHANNEL_COUNT


class PlcProgramError(Exception):
    """Raised when a PLC program is invalid or cannot execute."""


@dataclass(frozen=True)
class CompiledAssignment:
    target_kind: str
    target_index: int
    expression: str
    code: object


@dataclass(frozen=True)
class PlcProgram:
    assignments: tuple[CompiledAssignment, ...]

    def execute(self, inputs: dict[str, list[int | bool]]) -> dict[str, list[int]]:
        outputs = {
            "DO": [0] * CHANNEL_COUNT,
            "AO": [0] * CHANNEL_COUNT,
        }
        names = _build_name_map(inputs, outputs)

        for assignment in self.assignments:
            value = _eval_expression(assignment.code, names)
            if assignment.target_kind == "DO":
                normalized = 1 if bool(value) else 0
            else:
                normalized = _clamp_analog(value)

            outputs[assignment.target_kind][assignment.target_index] = normalized
            names[f"{assignment.target_kind}{assignment.target_index}"] = normalized

        return outputs


def compile_program(source: str) -> PlcProgram:
    assignments: list[CompiledAssignment] = []

    for line_number, raw_line in enumerate(source.splitlines(), start=1):
        line = raw_line.split("#", 1)[0].strip()
        if not line:
            continue

        if "=" not in line:
            raise PlcProgramError(f"Line {line_number}: expected TARGET = EXPRESSION")

        target_text, expr_text = [part.strip() for part in line.split("=", 1)]
        target_kind, target_index = _parse_target(target_text, line_number)
        if not expr_text:
            raise PlcProgramError(f"Line {line_number}: missing expression")

        try:
            parsed = ast.parse(expr_text, mode="eval")
        except SyntaxError as exc:
            raise PlcProgramError(f"Line {line_number}: invalid expression syntax") from exc

        _validate_expression(parsed, line_number)
        assignments.append(
            CompiledAssignment(
                target_kind=target_kind,
                target_index=target_index,
                expression=expr_text,
                code=compile(parsed, f"<plc-program:{line_number}>", "eval"),
            )
        )

    if not assignments:
        raise PlcProgramError("Program is empty")

    return PlcProgram(tuple(assignments))


def sample_program() -> str:
    return "\n".join(
        (
            "# Digital logic",
            "DO0 = DI0",
            "DO1 = DI1 and not DI0",
            "DO2 = AI0 > 4000",
            "",
            "# Analog logic",
            "AO0 = AI0",
            "AO1 = clamp(AI1 + 500, 0, 16383)",
            "AO2 = 16383 if DI2 else 0",
        )
    )


ALLOWED_FUNCTIONS = {
    "min": min,
    "max": max,
    "abs": abs,
    "clamp": lambda value, low, high: max(low, min(high, value)),
}

ALLOWED_NODES = (
    ast.Expression,
    ast.BoolOp,
    ast.BinOp,
    ast.UnaryOp,
    ast.IfExp,
    ast.Compare,
    ast.Call,
    ast.Name,
    ast.Load,
    ast.Constant,
    ast.And,
    ast.Or,
    ast.Not,
    ast.Add,
    ast.Sub,
    ast.Mult,
    ast.Div,
    ast.FloorDiv,
    ast.Mod,
    ast.USub,
    ast.UAdd,
    ast.Eq,
    ast.NotEq,
    ast.Lt,
    ast.LtE,
    ast.Gt,
    ast.GtE,
)


def _parse_target(target_text: str, line_number: int) -> tuple[str, int]:
    if len(target_text) < 3:
        raise PlcProgramError(f"Line {line_number}: invalid target '{target_text}'")

    target_kind = target_text[:2].upper()
    if target_kind not in {"DO", "AO"}:
        raise PlcProgramError(f"Line {line_number}: target must be DO0..DO7 or AO0..AO7")

    try:
        index = int(target_text[2:])
    except ValueError as exc:
        raise PlcProgramError(f"Line {line_number}: invalid target '{target_text}'") from exc

    if not 0 <= index < CHANNEL_COUNT:
        raise PlcProgramError(f"Line {line_number}: channel index must be 0..{CHANNEL_COUNT - 1}")

    return target_kind, index


def _validate_expression(node: ast.AST, line_number: int) -> None:
    for child in ast.walk(node):
        if not isinstance(child, ALLOWED_NODES):
            raise PlcProgramError(
                f"Line {line_number}: unsupported expression element {type(child).__name__}"
            )

        if isinstance(child, ast.Call):
            if not isinstance(child.func, ast.Name) or child.func.id not in ALLOWED_FUNCTIONS:
                raise PlcProgramError(
                    f"Line {line_number}: only {', '.join(sorted(ALLOWED_FUNCTIONS))} are allowed"
                )
            if child.keywords:
                raise PlcProgramError(f"Line {line_number}: keyword arguments are not supported")

        if isinstance(child, ast.Name):
            if child.id not in ALLOWED_FUNCTIONS and not _is_signal_name(child.id):
                raise PlcProgramError(f"Line {line_number}: unknown name '{child.id}'")


def _is_signal_name(name: str) -> bool:
    if len(name) < 3:
        return False

    prefix = name[:2].upper()
    if prefix not in {"DI", "DO", "AI", "AO"}:
        return False

    try:
        index = int(name[2:])
    except ValueError:
        return False

    return 0 <= index < CHANNEL_COUNT


def _build_name_map(
    inputs: dict[str, list[int | bool]], outputs: dict[str, list[int]]
) -> dict[str, int | bool | object]:
    names: dict[str, int | bool | object] = dict(ALLOWED_FUNCTIONS)

    for prefix in ("DI", "DO", "AI", "AO"):
        values = inputs.get(prefix, outputs.get(prefix))
        if values is None:
            raise PlcProgramError(f"Missing signal set {prefix}")
        for index, value in enumerate(values):
            names[f"{prefix}{index}"] = value

    return names


def _eval_expression(code: object, names: dict[str, int | bool | object]) -> int | bool | float:
    try:
        return eval(code, {"__builtins__": {}}, names)
    except Exception as exc:
        raise PlcProgramError(f"Program execution failed: {exc}") from exc


def _clamp_analog(value: object) -> int:
    try:
        integer = int(float(value))
    except (TypeError, ValueError) as exc:
        raise PlcProgramError(f"Analog expression must produce a number, got {value!r}") from exc
    return max(0, min(ANALOG_MAX_14BIT, integer))
