// A reverseLookup engine whose prepare never settles; the console marker
// counts how often the host asks it to prepare.
export default class {
  static prepareReverseLookup() {
    console.log("revhang prepare");
    return new Promise(() => {});
  }

  static reverseLookup() {
    return [];
  }
}
