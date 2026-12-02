import Testing

struct KeyboardEventMappingTests {
    /// Every keyCode with a web code must map back to itself, and the
    /// table must stay near its known size so a gutted mapping fails.
    @Test func webCodeRoundTripsForAllMappedKeyCodes() {
        var mappedCount = 0
        for keyCode in UInt16(0)...200 {
            let webCode = KeyboardEventMapping.webCode(for: keyCode)
            guard !webCode.isEmpty else { continue }
            mappedCount += 1
            #expect(KeyboardEventMapping.keyCode(forWebCode: webCode) == keyCode)
        }
        #expect(mappedCount >= 100)
    }

    @Test func unknownCodesMapToNothing() {
        #expect(KeyboardEventMapping.webCode(for: 200) == "")
        #expect(KeyboardEventMapping.keyCode(forWebCode: "") == nil)
        #expect(KeyboardEventMapping.keyCode(forWebCode: "NoSuchCode") == nil)
    }

    @Test func namedKeysWinOverCharacters() {
        #expect(KeyboardEventMapping.webKey(for: 36, characters: "\r") == "Enter")
        #expect(KeyboardEventMapping.webKey(for: 49, characters: "x") == " ")
    }

    @Test func characterKeysFallThroughToCharacters() {
        #expect(KeyboardEventMapping.webKey(for: 0, characters: "a") == "a")
        // Numpad digits carry no named key; the characters tier answers.
        #expect(KeyboardEventMapping.webKey(for: 82, characters: "0") == "0")
        #expect(KeyboardEventMapping.webKey(for: 0, characters: nil) == "Unidentified")
        #expect(KeyboardEventMapping.webKey(for: 0, characters: "") == "Unidentified")
    }

    /// Keypad Clear sits where NumLock lives on PC keyboards: its W3C
    /// code is "NumLock" while its key stays "Clear".
    @Test func keypadClearFollowsW3CSplit() {
        #expect(KeyboardEventMapping.webCode(for: 71) == "NumLock")
        #expect(KeyboardEventMapping.webKey(for: 71, characters: nil) == "Clear")
        #expect(KeyboardEventMapping.location(for: 71) == 3)
    }

    @Test func numpadEnterSharesKeyWithMainEnter() {
        #expect(KeyboardEventMapping.webCode(for: 76) == "NumpadEnter")
        #expect(KeyboardEventMapping.webKey(for: 76, characters: nil) == "Enter")
        #expect(KeyboardEventMapping.location(for: 76) == 3)
    }

    @Test func locationsAreStandardOrNumpad() {
        #expect(KeyboardEventMapping.location(for: 82) == 3)  // Numpad0
        #expect(KeyboardEventMapping.location(for: 0) == 0)   // KeyA
    }

    /// The modifiers, Caps Lock and Fn sit at 54...63; keypad Clear and the
    /// JIS input-source keys are ordinary keys.
    @Test func stateOnlyKeysAreTheModifiersCapsLockAndFn() {
        for keyCode in UInt16(0)...200 {
            #expect(KeyboardEventMapping.isStateOnlyKey(keyCode) == (54...63).contains(keyCode))
        }
    }
}

struct ShiftHoldTests {
    private let letterA = UInt16(0)

    @Test func typingAnotherKeyMarksTheHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        #expect(!hold.hasTypedOtherKey)
        hold.keyDown(keyCode: letterA, shiftDown: true)
        #expect(hold.hasTypedOtherKey)
    }

    @Test func spaceAloneDoesNotMarkTheHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        hold.keyDown(keyCode: KeyCode.space, shiftDown: true)
        hold.keyDown(keyCode: KeyCode.space, shiftDown: true)
        #expect(!hold.hasTypedOtherKey)
    }

    @Test func spaceKeepsAMarkedHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        hold.keyDown(keyCode: letterA, shiftDown: true)
        hold.keyDown(keyCode: KeyCode.space, shiftDown: true)
        #expect(hold.hasTypedOtherKey)
    }

    @Test func releasingShiftEndsTheHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        hold.keyDown(keyCode: letterA, shiftDown: true)
        hold.modifiersChanged(shiftDown: false)
        #expect(!hold.hasTypedOtherKey)
    }

    /// The other Shift joining, or another modifier changing, continues it.
    @Test func modifierChangesWithShiftStillDownKeepTheHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        hold.keyDown(keyCode: letterA, shiftDown: true)
        hold.modifiersChanged(shiftDown: true)
        #expect(hold.hasTypedOtherKey)
    }

    /// A key typed without Shift means its release went unseen.
    @Test func keyWithoutShiftEndsTheHold() {
        var hold = ShiftHold()
        hold.modifiersChanged(shiftDown: true)
        hold.keyDown(keyCode: letterA, shiftDown: true)
        hold.keyDown(keyCode: letterA, shiftDown: false)
        #expect(!hold.hasTypedOtherKey)
    }

    /// A hold that began before any modifier change was seen: the next
    /// change with Shift still down continues it, and the release ends it.
    @Test func holdSeenFirstThroughAKeyDown() {
        var hold = ShiftHold()
        hold.keyDown(keyCode: letterA, shiftDown: true)
        #expect(hold.hasTypedOtherKey)
        hold.modifiersChanged(shiftDown: true)
        #expect(hold.hasTypedOtherKey)
        hold.modifiersChanged(shiftDown: false)
        #expect(!hold.hasTypedOtherKey)
    }
}
