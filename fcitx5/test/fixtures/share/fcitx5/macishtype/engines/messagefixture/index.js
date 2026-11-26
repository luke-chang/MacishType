// Engine messages. KeyA shows one over a composition, KeyE shows one that
// retires itself, KeyF one whose negative duration keeps it up, KeyB replaces
// it with candidates, KeyC retires it and Escape ends the composition. KeyG
// shows one with no composition, KeyH shows one while declining the key, and
// KeyJ enters associated mode while declining it. Every other key is logged,
// so the test can see that keys still reach the engine while a message is
// up.
export default class {
  handleKey(event) {
    if (event.code === "KeyA") {
      event.updateMarkedText("a");
      event.updateMessage("No match");
      return true;
    }
    if (event.code === "KeyE") {
      event.updateMarkedText("e");
      event.updateMessage("Short-lived", { duration: 800 });
      return true;
    }
    if (event.code === "KeyF") {
      event.updateMarkedText("f");
      event.updateMessage("Stays", { duration: -1 });
      return true;
    }
    if (event.code === "KeyB") {
      event.updateCandidates(["甲"]);
      return true;
    }
    if (event.code === "KeyC") {
      event.updateMessage("");
      return true;
    }
    if (event.code === "KeyG") {
      event.updateMessage("Idle");
      return true;
    }
    if (event.code === "KeyH") {
      event.updateMessage("Passed");
      return false;
    }
    if (event.code === "KeyJ") {
      event.enterAssociatedMode("字", ["典"]);
      return false;
    }
    if (event.code === "Escape") {
      event.resetContext();
      return true;
    }
    console.log(
      `seen ${event.code} message=${event.message} ` +
        `visible=${event.candidateWindow.isVisible} ` +
        `composing=${event.isComposing}`
    );
    return false;
  }
}
