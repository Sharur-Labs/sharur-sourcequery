import { caption } from './layout.js';
import { show } from './board.js';

export function publish(title, compact) {
  let label = caption(title);
  if (compact) {
    label = '…';
  } else {
    show(label);
  }
  show(label);
}
