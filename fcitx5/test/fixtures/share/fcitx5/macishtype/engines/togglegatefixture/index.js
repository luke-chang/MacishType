// No capability declared: the toggle follows the language gate.
console.log(
  `togglegatefx eval keys=${JSON.stringify(Object.keys(manifest.toggle))}`,
);

export default class {
  handleKey() {
    return false;
  }
}
