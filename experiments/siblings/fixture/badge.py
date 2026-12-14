def normalize_name(name):
    return name.strip()


def render_label(title, section):
    return f"{title} / {section}"


def make_label(person, section):
    title = normalize_name(person)
    return render_label(title, section)


def local_copy(customer, team):
    title = normalize_name(customer)
    return render_label(title, team)


def blank_space():
    return " "


def preview_line(name):
    padding = blank_space()
    return normalize_name(name + padding)


class Header:
    def caption(self, title):
        clean = normalize_name(title)
        return render_label(clean, "header")


class Footer:
    def caption(self, title):
        clean = normalize_name(title)
        return render_label(clean, "footer")


def marked_label(title):
    return render_label(title, "label") + blank_space()
