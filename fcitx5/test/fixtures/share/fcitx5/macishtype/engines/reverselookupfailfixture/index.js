// A reverseLookup engine whose prepare always rejects; the console marker
// counts how often the host asks it to prepare.
export default class {
  static async prepareReverseLookup() {
    console.log("revfail prepare");
    throw new Error("no index");
  }

  static reverseLookup(character) {
    console.log(`revfail lookup:${character}`);
    return [];
  }
}
