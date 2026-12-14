import { frame } from './frame.js';

export function addSalutation(person) {
    const message = 'Hello, ' + person;
    return frame(message);
}
