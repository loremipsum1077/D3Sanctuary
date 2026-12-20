"""MS ABI substitutions for diagnostic-only console objects. Preserve size checks."""


def adapt_layouts(src, overlay_file):
    def edit(path, *pairs):
        data = (src / path).read_text(encoding="utf-8")
        for old, new in pairs:
            if data.count(old) != 1:
                raise ValueError(f"Review desktop layout in {path}")
            data = data.replace(old, new)
        overlay_file(path, data.encode())

    # MSVC cannot reuse the four bytes after the reference count.
    base = "BlizzardCore/Include/Blizzard/"
    edit(base + "Lock.h", ("int32 m_RefCount;  // 0x08",
                           "int32 m_RefCount;\nprotected:\n    int32 m_numRequiredInputs;"))
    edit(base + "Util/Jobs.h", ("int m_numRequiredInputs;  // 0x0c", ""),
         ("static_assert(sizeof(Job) ==", """struct JobLayout : Job {
    static constexpr bool valid() {
        return __builtin_offsetof(JobLayout, m_numRequiredInputs) == 12 &&
               __builtin_offsetof(JobLayout, m_Inputs) == 16;
    }
};
static_assert(JobLayout::valid());
static_assert(sizeof(Job) =="""))

    # ParentTask and ReadRecordTask are siblings. Use the spare slot at 0x64
    # for the counter or offset. On desktop the event follows the counter.
    io = "X/Common/Console/IO/ConsoleIO_Tasks"
    edit(io + ".h", ("volatile int32 m_nChildAndSelfCount;  // 0x70", ""),
         ("int32 m_nOffsetInFirstSector;  // 0x64", ""),
         ("ThreadIndex m_nCreatorThread;  // 0x60", """ThreadIndex m_nCreatorThread;
    union {
        volatile int32 m_nChildAndSelfCount;
        int32 m_nOffsetInFirstSector;
    };"""),
         ("static_assert(sizeof(ReadRecordTask) ==", """struct ReadLayout : ReadRecordTask {
    static constexpr bool valid() {
        return __builtin_offsetof(ReadLayout, m_nOffsetInFirstSector) == 0x64 &&
               __builtin_offsetof(ReadLayout, m_pDest) == 0x70;
    }
};
static_assert(ReadLayout::valid());
static_assert(sizeof(ReadRecordTask) =="""))
    edit(io + ".cpp",
         (": m_nChildAndSelfCount(0),\n      m_nChildResult", ": m_nChildResult"),
         ("m_fAnyChildFailed(FALSE)\n{", "m_fAnyChildFailed(FALSE)\n{\n    m_nChildAndSelfCount = 0;"),
         (": m_nOffsetInFirstSector(0),\n      m_nReadSectorCount", ": m_nReadSectorCount"),
         ("m_nSize(0)\n{\n}\n\nvoid ReadRecordTask::Initialize",
          "m_nSize(0)\n{\n    m_nOffsetInFirstSector = 0;\n}\n\nvoid ReadRecordTask::Initialize"))

    # MS virtual inheritance adds a vbptr for each interface. Separate the
    # interface vptrs from the one shared trailing reference object. This is
    # only for compiling the mail sender value read, never for SDK dispatch.
    lobby = "Contrib/Contrib/DemonWare/bdLobby/bdLobbyCommon/"
    for name in ("bdSerializable", "bdTaskResult"):
        path = lobby + name + ".h"
        text = (src / path).read_text(encoding="utf-8")
        start = f"class {name} : public virtual bdReferencable"
        body = text.split(start)[-1].split("};")[0]
        methods = [line for line in body.splitlines() if line.strip().startswith("virtual ")]
        if len(methods) != 3:
            raise ValueError(f"Review virtual interface for {name}")
        interface = name + "Interface"
        declarations = "\n".join(methods).replace("~" + name, "~" + interface)
        edit(path, (start, f"class {interface} {{\npublic:\n{declarations}\n}};\n"
                    f"class {name} : public {interface}, public bdReferencable"))
    edit(lobby + "bdUserAccountID.h",
         ("public bdTaskResult, public bdSerializable",
          "public bdTaskResultInterface, public bdSerializableInterface"),
         ("bdOnlineUserID m_userID;  // 0x20", "bdOnlineUserID m_userID;\n    bdReferencable reference;"),
         ("static_assert(sizeof(bdUserAccountID) ==", """static_assert(__builtin_offsetof(bdUserAccountID, m_accountType) == 0x10);
static_assert(__builtin_offsetof(bdUserAccountID, m_userID) == 0x20);
static_assert(sizeof(bdUserAccountID) =="""))
