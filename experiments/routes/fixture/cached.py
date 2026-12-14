from canvas import draw


def viaCache(person, warmed=False):
    if warmed:
        return cache(person)
    return viaCache(person, True)


def cache(person):
    return draw(person, "cached")
