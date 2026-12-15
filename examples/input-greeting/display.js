const message = document.querySelector('#message');
const literal = document.querySelector('#literal');

function setLiteralText(value) {
  literal.textContent = value;
}

function updatePreview() {
  const value = message.value;
  setLiteralText(value);
}

message.value = '<strong>Guest</strong>';
message.addEventListener('input', updatePreview);
updatePreview();
