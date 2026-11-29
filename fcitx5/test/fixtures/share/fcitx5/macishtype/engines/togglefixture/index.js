// Exercises the capability-backed manifest.toggle surface and the
// conversion behind it end to end:
//   eval          - the key exists (and reads) from the first evaluated
//                   statement, before any session; the manifest declares no
//                   language, so the capability alone makes it available
//   self-write    - a JS write acts immediately and fires NO togglechange
//   togglechange  - a host-side flip (the toggle key or the status-area
//                   action) dispatches the event with the changed key
//   read          - the current value
// a and b commit Traditional text; s stages it, for a focus-out to commit.
console.log(
  `togglefx eval value=${String(manifest.toggle.outputToSimplified)} ` +
    `keys=${JSON.stringify(Object.keys(manifest.toggle))}`,
);

addEventListener("togglechange", (event) => {
  console.log(
    `togglefx togglechange key=${event.key} ` +
      `value=${String(manifest.toggle.outputToSimplified)}`,
  );
});

export default class {
  handleKey(event) {
    if (event.key === "a") {
      manifest.toggle.outputToSimplified = true;
      console.log(
        `togglefx self-write value=${String(manifest.toggle.outputToSimplified)}`,
      );
      event.commit("國語");
      return true;
    }
    if (event.key === "b") {
      console.log(
        `togglefx read value=${String(manifest.toggle.outputToSimplified)}`,
      );
      event.commit("國語");
      return true;
    }
    if (event.key === "s") {
      event.updateMarkedText("頭髮", { staged: -1 });
      return true;
    }
    return false;
  }
}
