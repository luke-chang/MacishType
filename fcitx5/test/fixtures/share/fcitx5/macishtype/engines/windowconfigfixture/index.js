// KeyA opens a list with per-update overrides (labels "45", pageSize 2) and
// KeyL one without; KeyB takes the list down and KeyM shows a message in its
// place; KeyW writes manifest.candidateWindow (labels "6789", pageSize 4);
// KeyC commits 中, which the scratch dictionary has follow-ups for, and in
// associated mode KeyL resends them with pageSize 2. KeyZ logs the
// snapshot's configuration, numbered so a run can tell its reports apart, in
// associated mode too. Every label is a digit, so no letter key selects.
let reports = 0;

function report(event) {
  const cw = event.candidateWindow;
  reports += 1;
  console.log(
    `cw${reports} visible=${cw.isVisible} labels=${cw.indexLabels} ` +
      `pageSize=${cw.pageSize} index=${cw.candidateIndex("4")}`,
  );
}

const items = ["c0", "c1", "c2", "c3", "c4", "c5", "c6"];

export default class {
  handleKey(event) {
    switch (event.code) {
      case "KeyA":
        event.updateCandidates(items, { indexLabels: "45", pageSize: 2 });
        return true;
      case "KeyL":
        event.updateCandidates(items);
        return true;
      case "KeyB":
        event.updateCandidates([]);
        return true;
      case "KeyM":
        event.updateMessage("note");
        return true;
      case "KeyW":
        manifest.candidateWindow.indexLabels = "6789";
        manifest.candidateWindow.pageSize = 4;
        return true;
      case "KeyC":
        event.commit("中");
        return true;
      case "KeyZ":
        report(event);
        return true;
    }
    return false;
  }

  handleAssociatedKey(event) {
    switch (event.code) {
      case "KeyL":
        event.updateCandidates(["文", "國", "心"], { pageSize: 2 });
        return true;
      case "KeyZ":
        report(event);
        return true;
    }
    return false;
  }
}
