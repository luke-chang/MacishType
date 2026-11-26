// Declares the fullwidthInput capability. Idle, it declines every key but
// KeyZ, which starts a composition, KeyX, which starts one with its first
// character staged, KeyQ, which enters associated mode holding "q", and
// KeyM, which shows a message; composing, it takes every key except Digit1,
// which it declines, and Escape ends the composition.
console.log("fullwidthfixture loaded");
export default class {
  handleKey(event) {
    console.log(`fullwidthfx key=${JSON.stringify(event.key)} ` +
                `composing=${event.isComposing} message=${event.message}`);
    if (!event.isComposing) {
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
