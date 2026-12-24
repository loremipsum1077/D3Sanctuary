"""Pair PS3 message numbers with PC ones: same type, same order."""
import difflib
import pickle

from where import WORK

A, At = pickle.load(open(WORK + "pc.pkl", "rb"))
B, Bt = pickle.load(open(WORK + "ps3.pkl", "rb"))
na, nb = sorted(A), sorted(B)
a, b = [At[A[n][0]][0] for n in na], [Bt[B[n][0]][0] for n in nb]
pairs = {}
for kind, i1, i2, j1, _ in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
    if kind == "equal":
        pairs.update((nb[j1 + k], na[i1 + k]) for k in range(i2 - i1))
# Same type and order is not proof. These were corrected by name, using the table
# in Rehydrated (BSD-3-Clause, Copyright 2026 Crypto137), which agrees with the rest.
# None: the PC has no such message, or registers it without handling it.
pairs.update({
    4: None, 5: None, 6: None, 7: None,        # preload: the PC disconnects on these
    8: None,                                   # player warping: the same
    37: 62, 38: None,                          # connection established, add player
    29: 54,                                    # accepted death
    92: 116, 95: 118, 96: None,                # stack portion, notify and decrease
    273: None, 274: 297,                       # repair answer, vendor train
    292: 315, 294: 317, 295: 318,              # event skip, promote game
    341: None, 342: None,                      # console hero and account checks
})
pairs = {ps3: pc for ps3, pc in pairs.items() if pc}
pickle.dump(pairs, open(WORK + "nummap.pkl", "wb"))
print(len(pairs), "pairs")
