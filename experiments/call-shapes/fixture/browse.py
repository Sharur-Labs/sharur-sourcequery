from labels import label, label as decorate


def show_labels(title, extras):
    decorate(title)
    label(title="Poster")
    decorate(title, prefix="Display", suffix="!")
    decorate(title, *extras)
    label()
    label(*extras)
    decorate(*extras)
