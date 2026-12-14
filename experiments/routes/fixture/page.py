from cached import cache, viaCache
from canvas import draw
from fresh import backup, fresh
from variations import decorate


def page(person):
    viaCache(person); fresh(person)
    decorate(person)
    draw(); draw(*[person])
    record_preview(person)


def comparison(person):
    cache(person)
    backup(person)


def parallel(person):
    fresh(person); fresh(person)


def cycleOnly(person, retries=1):
    if retries:
        return cycleOnly(person, retries - 1)
    return person
