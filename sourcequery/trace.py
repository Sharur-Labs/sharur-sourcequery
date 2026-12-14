"""Compile the TRACE navigation command to a parameterized SQL query."""

from collections.abc import Iterator, Mapping
import re


_SYNTAX = "TRACE PARAMETER <value> [IN <value>] [TO <value>] [LIMIT <integer>]"
_MAX_LIMIT = (1 << 63) - 1
_TOKEN = re.compile(
    r"\s+|--[^\r\n]*|/\*[\s\S]*?\*/"
    r"|(?P<string>'(?:[^']|'')*')"
    r"|(?P<binding>:[a-zA-Z_][a-zA-Z_0-9]*)"
    r"|(?P<word>[a-zA-Z_][a-zA-Z_0-9]*)"
    r"|(?P<integer>[0-9]+)"
    r"|(?P<punctuation>[\s\S])"
)
_Token = tuple[str, str]


def _tokens(statement: str) -> Iterator[_Token]:
    for match in _TOKEN.finditer(statement):
        if match.lastgroup is not None:
            yield match.lastgroup, match[0]


def _is_keyword(token: _Token | None, keyword: str) -> bool:
    return token is not None and token[0] == "word" and token[1].upper() == keyword


def _text_value(token: _Token | None, parameters: Mapping[str, object]) -> str:
    if token is not None:
        kind, text = token
        if kind == "string":
            return text[1:-1].replace("''", "'")
        if kind == "binding":
            name = text[1:]
            if name not in parameters:
                raise ValueError(f"No value supplied for {text}.")
            value = parameters[name]
            if not isinstance(value, str):
                raise ValueError(f"{text} must be text in a TRACE command.")
            return value
    raise ValueError("TRACE expects a single-quoted string or a named value such as :name.")


def _read_limit(token: _Token | None) -> int:
    if token is None or token[0] != "integer":
        raise ValueError("TRACE LIMIT expects a nonnegative integer.")
    digits = token[1].lstrip("0") or "0"
    if len(digits) <= len(str(_MAX_LIMIT)):
        limit = int(digits)
        if limit <= _MAX_LIMIT:
            return limit
    raise ValueError(f"TRACE LIMIT must be at most {_MAX_LIMIT}.")


def compile_trace(
    statement: str, parameters: Mapping[str, object]
) -> tuple[str, dict[str, str | int]] | None:
    tokens = _tokens(statement)
    if not _is_keyword(next(tokens, None), "TRACE"):
        return None
    if not _is_keyword(next(tokens, None), "PARAMETER"):
        raise ValueError(f"Expected {_SYNTAX}.")

    conditions = ["parameter = :parameter"]
    bindings: dict[str, str | int] = {
        "parameter": _text_value(next(tokens, None), parameters)
    }
    token = next(tokens, None)
    for keyword, column in (("IN", "function_name"), ("TO", "callee")):
        if _is_keyword(token, keyword):
            bindings[column] = _text_value(next(tokens, None), parameters)
            conditions.append(f"{column} = :{column}")
            token = next(tokens, None)

    limit_clause = ""
    if _is_keyword(token, "LIMIT"):
        bindings["limit"] = _read_limit(next(tokens, None))
        limit_clause = " LIMIT :limit"
        token = next(tokens, None)

    if token == ("punctuation", ";"):
        token = next(tokens, None)
    if token is not None:
        raise ValueError(f"Expected {_SYNTAX}.")

    columns = "path, function_name, parameter, via, callee, argument_position, argument, call_line"
    where = " AND ".join(conditions)
    order = "path, function_line, call_line, call_id, argument_position, parameter_position, via"
    sql = f"SELECT {columns} FROM flows WHERE {where} ORDER BY {order}{limit_clause}"
    return sql, bindings
