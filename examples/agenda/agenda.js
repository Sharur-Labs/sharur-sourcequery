import { makeCaption } from "./caption.js";
import { makeCard } from "./board.js";

export function buildCard(title) {
    const caption = makeCaption(title);
    return makeCard(caption);
}
