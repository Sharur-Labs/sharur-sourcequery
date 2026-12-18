function cleanGuest(guest) {
  return guest.trim();
}

function formatBadge(text, team) {
  return `${text} / ${team}`;
}

function formatBanner(text, team, marker) {
  return `${text} / ${team} ${marker}`;
}

function buildBadge(guest, team) {
  const text = cleanGuest(guest);
  return formatBadge(text, team);
}

function clampScore(score, minimum) {
  const rounded = Math.round(score);
  return Math.max(rounded, minimum);
}

function badgeWithOption(guest, team, compact) {
  const text = cleanGuest(guest);
  return formatBadge(text, compact ? "" : team);
}

function bannerWithMarker(guest, team) {
  const text = cleanGuest(guest);
  return formatBanner(text, team, "*");
}

function reorderedBadge(guest, team) {
  const text = formatBadge(guest, team);
  return cleanGuest(text);
}

function changedTwice(guest, team, marker) {
  const text = cleanGuest(guest);
  return formatBanner(text, team, marker);
}

function directBadge(guest, team) {
  return formatBadge(guest, team);
}

function defaultSpace() {
  return " ";
}

function previewText(guest) {
  const padding = defaultSpace();
  return cleanGuest(guest + padding);
}

// Keep both definitions on one line to exercise distinct columns.
class Header { greet(title) { return formatBadge(title, "header") + defaultSpace(); } } class Footer { greet(title) { return formatBadge(title, "footer") + defaultSpace(); } }
