"""Query source code across a local repository."""

from .index import Index, QueryError, Result, TraceRow

__all__ = ["Index", "QueryError", "Result", "TraceRow"]
