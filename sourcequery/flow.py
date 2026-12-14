"""Track local parameter references through the shared syntax records.

Assignments take effect in source order, with block-local bindings expiring
at their lexical scope boundary. Branches and loops follow that same order.
The analysis uses parser-provided references within each function.
"""

from collections.abc import Iterable, Iterator
from dataclasses import dataclass
from itertools import groupby
from operator import attrgetter

from .model import Argument, Assignment, Call, Function, Parameter


@dataclass(frozen=True)
class Flow:
    parameter: Parameter
    call: Call
    argument: Argument
    via: tuple[str, ...]


@dataclass(frozen=True, slots=True)
class _Alias:
    name: str
    previous: "_Alias | None"
    length: int


_Origins = dict[Parameter, _Alias | None]


@dataclass(slots=True)
class _Binding:
    scope_end: int
    origins: _Origins


class _Bindings:
    def __init__(self, parameters: Iterable[Parameter]) -> None:
        self._by_name = {
            parameter.name: [_Binding(0, {parameter: None})] for parameter in parameters
        }

    def _visible(self, name: str, offset: int) -> list[_Binding]:
        stack = self._by_name.get(name, [])
        while stack and stack[-1].scope_end and stack[-1].scope_end <= offset:
            stack.pop()
        return stack

    def origins(
        self, identifiers: Iterable[str], offset: int, target: str | None = None
    ) -> _Origins:
        origins: _Origins = {}
        for name in identifiers:
            stack = self._visible(name, offset)
            if not stack:
                continue
            for parameter, alias in stack[-1].origins.items():
                previous_name = parameter.name if alias is None else alias.name
                if target is not None and target != previous_name:
                    alias = _Alias(target, alias, _length(alias) + 1)
                if parameter not in origins or _length(alias) < _length(origins[parameter]):
                    origins[parameter] = alias
        return origins

    def assign(self, assignments: Iterable[Assignment]) -> None:
        # Parallel targets share an offset. Read their right-hand sides before
        # updating the environment, as with a swap.
        updates = [
            (assignment, self.origins(assignment.identifiers, assignment.offset, assignment.name))
            for assignment in assignments
        ]
        for assignment, origins in updates:
            name = assignment.name
            stack = self._visible(name, assignment.offset)
            self._by_name[name] = stack
            if stack and assignment.scope_end in (0, stack[-1].scope_end):
                stack[-1].origins = origins
            else:
                stack.append(_Binding(assignment.scope_end, origins))


def _length(alias: _Alias | None) -> int:
    return alias.length if alias is not None else 0


def _via(alias: _Alias | None) -> tuple[str, ...]:
    names = []
    while alias is not None:
        names.append(alias.name)
        alias = alias.previous
    return tuple(reversed(names))


def flows(function: Function) -> Iterator[Flow]:
    """Yield one flow per parameter and argument, ordered by source location.

    When several alias paths reach one argument, prefer the shortest path.
    Expression reference order breaks ties.
    """
    if not function.parameters or not function.calls:
        return

    bindings = _Bindings(function.parameters)
    assignments = sorted(function.assignments, key=attrgetter("offset"))
    groups = groupby(assignments, key=attrgetter("offset"))
    pending = next(groups, None)
    arguments = sorted(
        ((call, argument) for call in function.calls for argument in call.arguments),
        key=lambda pair: pair[1].offset,
    )
    for call, argument in arguments:
        while pending is not None and pending[0] <= argument.offset:
            bindings.assign(pending[1])
            pending = next(groups, None)
        origins = bindings.origins(argument.identifiers, argument.offset)
        for parameter in sorted(origins, key=attrgetter("position")):
            yield Flow(parameter, call, argument, _via(origins[parameter]))
