function formatCaption(text) {
    return "Agenda: " + text;
}

export function makeCaption(title) {
    const subject = title;
    return formatCaption(subject);
}
