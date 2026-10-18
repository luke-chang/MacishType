// Opts out of handleNavigationKeys / handleIndexLabelKeys and replays the
// candidateWindow helpers itself, so navigationIntent() and candidateIndex()
// results are observable: intents feed navigateCandidates, a matched index
// label commits "ci<index>", everything else passes through unhandled. KeyZ
// logs the intents for hand-built key objects: modifiers that are not
// booleans, then Ctrl and Meta, then a keypad key with NumLock off and on,
// then keys remapped to and away from a navigation key, then a key the
// host could not name.
export default class {
  handleKey(event) {
    if (event.code === "KeyZ") {
      const direction = (fields) =>
        event.candidateWindow.navigationIntent(fields)?.direction ?? "none";
      console.log(
        `intentfx loose ${direction({ code: "Tab", shiftKey: 1 })} ` +
          `${direction({ code: "ArrowUp", altKey: "no" })} ` +
          `${direction({ code: "ArrowUp", shiftKey: true })}`,
      );
      console.log(
        `intentfx mods ${direction({ code: "ArrowUp", ctrlKey: true })} ` +
          `${direction({ code: "ArrowUp", metaKey: true })}`,
      );
      console.log(
        `intentfx keypad ${direction({ code: "Numpad3", key: "PageDown" })} ` +
          `${direction({ code: "Numpad3", key: "3" })}`,
      );
      console.log(
        `intentfx remap ${direction({ code: "KeyH", key: "ArrowLeft" })} ` +
          `${direction({ code: "ArrowUp", key: "a" })} ` +
          `${direction({ code: "KeyT", key: "Tab" })}`,
      );
      console.log(
        `intentfx unnamed ${direction({ code: "ArrowDown", key: "Unidentified" })}`,
      );
      return true;
    }
    if (event.code === "KeyA") {
      event.updateCandidates(
        ["c0", "c1", "c2", "c3", "c4", "c5", "c6"],
        { initialHighlight: 0, pageSize: 3 },
      );
      return true;
    }
    if (!event.candidateWindow.isVisible) return false;
    const intent = event.candidateWindow.navigationIntent(event);
    if (intent) {
      event.navigateCandidates(intent.direction, intent.options);
      return true;
    }
    const index = event.candidateWindow.candidateIndex(event.key);
    if (index !== null) {
      event.commit(`ci${index}`);
      return true;
    }
    return false;
  }
}
