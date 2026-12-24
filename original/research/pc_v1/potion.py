"""How much the console's health potion heals, for the PC's tooltip.

The console has one potion for all levels. It heals a share of the hero's life when it is
drunk, so the server says nothing of Hitpoints_Granted, the number on the potion itself. The PC prints that number: "Instantly restores 0 Life". So the bridge works
out what the server would heal and gives it to each potion, again whenever it changes.

In the server, at 813B10:
(0.6 + Health_Potion_Bonus_Heal_Percent) * Hitpoints_Max_Total + Health_Globe_Bonus_Health
"""
import struct

POTION = 304315                 # healthPotion_Console
SHARE = 0.6                     # in the console's Globals file
GRANTED, LIFE, GLOBE, BONUS = 122, 126, 89, 594     # the console's attributes, all floats
HERO, ENTER_KNOWN, EXIT_KNOWN, ATTRIBUTE, ATTRIBUTES = 50, 56, 57, 73, 74


class Potions:
    """Reads the server's messages and makes the ones that are missing."""
    def __init__(self):
        self.hero, self.values, self.potions, self.told = None, {}, set(), 0.0

    def heals(self):
        value = self.values.get
        life = value(LIFE, 0.0)
        return float(round((SHARE + value(BONUS, 0.0)) * life + value(GLOBE, 0.0))) if life else 0.0

    def hear(self, raw):
        """PS3 messages to pass on after this one."""
        number = int.from_bytes(raw[4:8], "big")
        if number not in (HERO, ENTER_KNOWN, EXIT_KNOWN, ATTRIBUTE, ATTRIBUTES) or len(raw) < 12:
            return []
        actor, new = int.from_bytes(raw[8:12], "big"), set()
        if number == HERO:
            self.hero = actor
        elif number == ENTER_KNOWN:
            if int.from_bytes(raw[12:16], "big") == POTION:
                self.potions.add(actor)
                new = {actor}
        elif number == EXIT_KNOWN:
            self.potions.discard(actor)
        elif actor == self.hero or actor in self.potions:
            count = 1 if number == ATTRIBUTE else int.from_bytes(raw[12:16], "big")
            start = 12 if number == ATTRIBUTE else 16
            for at in range(start, min(start + 16 * count, len(raw) - 15), 16):
                with_parameter, _, key, value = struct.unpack_from(">3If", raw, at)
                if actor != self.hero:
                    new |= {actor} if key == GRANTED else set()
                elif not with_parameter and key in (LIFE, GLOBE, BONUS):
                    self.values[key] = value
        heals = self.heals()
        if heals != self.told:
            self.told, new = heals, self.potions
        if not heals:
            return []
        return [struct.pack(">HHI4If", 28, 0, ATTRIBUTE, potion, 0, 0, GRANTED, heals) for potion in sorted(new)]
