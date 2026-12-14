import { addSalutation } from './salutation.js';

function greet(name) {
    const recipient = name;
    return addSalutation(recipient);
}
