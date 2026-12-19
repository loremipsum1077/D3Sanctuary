#include "X/Common/Definitions/ActorDefinition.h"
#include "X/Common/Definitions/SceneDefinition.h"
#include "X/Common/Definitions/MarkerSetDefinition.h"
#include "X/Common/SNO/SNOFiles.h"
#include "X/Sigma/TypeDescriptor/TypeDescriptor.h"
#include "X/Sigma/Memory/SigmaMemory.h"
#include <cmath>
#include <cstring>
#include "serialized_blocks.inc"

namespace {
// Private little-endian fixture format. Never deserialize runtime pointers.
enum Kind : uint32 { Scene = 1, Markers = 2, Monster = 3 };
struct Header {
    uint32 version;
    Kind kind;
    SNO id;
    SerializeData block;
};
static_assert(sizeof(Header) == 20);
struct File : SNOElement {
    const DefinitionBytes& bytes;
    explicit File(const DefinitionBytes& b) : SNOElement{}, bytes(b) {}
};

template<class T>
void append(DefinitionBytes& bytes, T value) {
    const auto* p = reinterpret_cast<const uint8*>(&value);
    bytes.insert(bytes.end(), p, p + sizeof(value));
}

Header read_header(File& file, Kind kind, SNO id, uint32 start, uint32 stride) {
    Header h{};
    SNOFileRead(&file, 0, sizeof(h), &h);
    if (h.version != 1 || h.kind != kind || h.id != id || h.block.dwOffset != start ||
        file.bytes.size() < start || h.block.dwSize != file.bytes.size() - start ||
        h.block.dwSize % stride || h.block.dwSize / stride > 1024)
        throw std::logic_error("invalid fixture definition");
    return h;
}

struct Release {
    void operator()(void* p) const { SigmaMemoryFree(p, nullptr); }
};
template<class T, class Fn>
void decode(File& file, SerializeData block, Fn accept) {
    if (!block.dwSize) return;
    UnserializeData input{&file, nullptr, static_cast<uint32>(file.bytes.size()), nullptr, nullptr};
    std::unique_ptr<void, Release> storage(
        sLoadSerializedTracked(input, block, alignof(T), __FILE__, __LINE__, "fixture"));
    if (!storage) throw std::bad_alloc();
    auto* data = static_cast<const uint8*>(storage.get());
    for (uint32 i = 0; i < block.ElementCount(sizeof(T)); ++i) {
        T value;
        std::memcpy(&value, data + i * sizeof(T), sizeof(T));
        accept(value);
    }
}
struct DiskMonster { float height, radius; };
struct DiskCircle { float x, y, radius; };
constexpr uint32 sceneStart = sizeof(Header) + 6 * sizeof(float);
}

// Only fixture File instances enter the recovered serialized-block reader.
void SNOFileRead(SNOElement* element, uint32 offset, uint32 size, void* out) {
    const auto& bytes = static_cast<File*>(element)->bytes;
    if (offset > bytes.size() || size > bytes.size() - offset)
        throw std::logic_error("truncated definition");
    std::memcpy(out, bytes.data() + offset, size);
}

DefinitionBytes scene_bytes(SNO id, SNO marker) {
    DefinitionBytes bytes;
    append(bytes, Header{1, Scene, id, {sceneStart, sizeof(SNO)}});
    for (float f : {0.f, 0.f, 0.f, 128.f, 128.f, 8.f}) append(bytes, f);
    append(bytes, marker);
    return bytes;
}
DefinitionBytes marker_bytes(SNO id, float radius) {
    DefinitionBytes bytes;
    append(bytes, Header{1, Markers, id, {sizeof(Header), sizeof(DiskCircle)}});
    append(bytes, DiskCircle{32, 32, radius});
    return bytes;
}

std::shared_ptr<void> load_scene(SNO id, const DefinitionBytes& bytes) {
    File file(bytes);
    auto h = read_header(file, Scene, id, sceneStart, sizeof(SNO));
    float bounds[6];
    SNOFileRead(&file, sizeof(Header), sizeof(bounds), bounds);
    for (int i = 0; i < 6; ++i)
        if (!std::isfinite(bounds[i]) || (i >= 3 && bounds[i] <= 0))
            throw std::logic_error("invalid bounds");
    auto scene = std::make_shared<SceneDefinition>();
    scene->tHeader.Initialize(id, FALSE, FALSE, FALSE, TRUE);
    scene->aabbBounds.wp.Set(bounds[0], bounds[1], bounds[2]);
    scene->aabbBounds.wvExt.Set(bounds[3], bounds[4], bounds[5]);
    scene->serMarkerSets = h.block;
    decode<SNO>(file, h.block, [&](SNO marker) {
        if (marker < 0) throw std::logic_error("invalid marker reference");
        // Resolve dependencies before publishing a scene to the cache.
        ScopedMarkerSetDefinitionLockR dependency(marker);
        scene->arMarkerSets.Add_Tracked(marker);
    });
    return scene;
}

std::shared_ptr<void> load_markers(SNO id, const DefinitionBytes& bytes) {
    File file(bytes);
    auto h = read_header(file, Markers, id, sizeof(Header), sizeof(DiskCircle));
    auto marker = std::make_shared<MarkerSetDefinition>();
    marker->tHeader.Initialize(id, FALSE, FALSE, FALSE, TRUE);
    marker->nLabel = -1;
    marker->serNoSpawns = h.block;
    decode<DiskCircle>(file, h.block, [&](DiskCircle c) {
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.radius) || c.radius <= 0)
            throw std::logic_error("invalid exclusion circle");
        Circle circle;
        circle.Set(c.x, c.y, c.radius);
        marker->tNoSpawnSet.Add_Tracked(circle);
    });
    return marker;
}

DefinitionBytes actor_bytes(SNO actor, float height, float radius) {
    DefinitionBytes bytes;
    append(bytes, Header{1, Monster, actor, {sizeof(Header), sizeof(DiskMonster)}});
    append(bytes, DiskMonster{height, radius});
    return bytes;
}

std::shared_ptr<void> load_actor(SNO id, const DefinitionBytes& bytes) {
    File file(bytes);
    auto h = read_header(file, Monster, id, sizeof(Header), sizeof(DiskMonster));
    if (h.block.dwSize != sizeof(DiskMonster)) throw std::logic_error("invalid monster count");
    auto actor = std::make_shared<ActorDefinition>();
    actor->tHeader.Initialize(id, FALSE, FALSE, FALSE, TRUE);
    actor->eType = ACTORTYPE_MONSTER;
    decode<DiskMonster>(file, h.block, [&](DiskMonster m) {
        if (!(m.height > 0 && m.height < 10000 && m.radius > 0 && m.radius < 10000))
            throw std::logic_error("invalid monster bounds");
        actor->wcylBounds.Set(Vector3D(0, 0, 0), m.height, m.radius);
        actor->wsBounds.Set(Vector3D(0, 0, 0), 0);
    });
    return actor;
}
