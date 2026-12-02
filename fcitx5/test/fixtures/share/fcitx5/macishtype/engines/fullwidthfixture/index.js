// Declares the fullwidthInput capability. Idle, it declines every key but
// KeyZ, which starts a composition, KeyX, which starts one with its first
// character staged, KeyQ, which enters associated mode holding "q", KeyM,
// which shows a message, and KeyL, from which on its togglechange listener
// writes every host flip back; composing, it takes every key except Digit1,
// which it declines, and Escape ends the composition. KeyW flips the mode
// through manifest.toggle in either state, then declines while idle and
// takes the key while composing.
console.log(
  `fullwidthfx eval value=${String(manifest.toggle.fullwidthInput)} ` +
    `keys=${JSON.stringify(Object.keys(manifest.toggle))}`,
);

let revertFlips = false;
addEventListener("togglechange", (event) => {
  console.log(
    `fullwidthfx togglechange key=${event.key} ` +
      `value=${String(manifest.toggle.fullwidthInput)}`,
  );
  if (revertFlips) {
    manifest.toggle.fullwidthInput = !manifest.toggle.fullwidthInput;
  }
});

export default class {
  handleKey(event) {
    console.log(`fullwidthfx key=${JSON.stringify(event.key)} ` +
                `composing=${event.isComposing} message=${event.message}`);
    if (event.code === "KeyW") {
      manifest.toggle.fullwidthInput = !manifest.toggle.fullwidthInput;
      console.log(
        `fullwidthfx write value=${String(manifest.toggle.fullwidthInput)}`,
      );
      return event.isComposing;
    }
    if (!event.isComposing) {
      if (event.code === "KeyL") {
        revertFlips = true;
        return true;
      }
      if (event.code === "KeyM") {
        event.updateMessage("Hint");
        return true;
      }
      if (event.code === "KeyX") {
        event.updateMarkedText("xy", { staged: 1 });
        return true;
      }
      if (event.code === "KeyQ") {
        event.enterAssociatedMode("q", ["r"]);
        return true;
      }
      if (event.code !== "KeyZ") {
        return false;
      }
      event.updateMarkedText("z");
      return true;
    }
    if (event.key === "Escape") {
      event.updateMarkedText("");
      return true;
    }
    return event.code !== "Digit1";
  }

  compositionEnded() {
    console.log("fullwidthfx compositionEnded");
  }
}
