#pragma once
#include "common.hpp"

namespace enc {

class Archive;

struct Vertex { Vec3 pos, normal, uv, color; };

struct SubMesh {
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
    std::string texture;
    // Flattened render-ready copies of the vertex data. Building these on every draw (as
    // the old code did) allocated four arrays and converted every vertex per frame for every
    // model instance - the single biggest CPU cost in dense maps. Filled once at load.
    std::vector<float> fPos, fNrm, fUV, fCol;
    bool hasVC = false;
    // Optional skinning: per vertex a bone index (weight is implicit 1.0 - the models only
    // use rigid parts, so every vertex follows exactly one bone). Empty = static mesh.
    std::vector<uint16_t> boneIdx;
    bool skinned() const { return boneIdx.size() == verts.size() && !boneIdx.empty(); }
    void prepare();
};

// One keyframe of one bone: position (bone-local, relative to the parent) and rotation as a
// unit quaternion (x,y,z,w) with w >= 0.
struct BoneKey {
    float t = 0.0f;
    Vec3 pos{0};
    Quat rot{1, 0, 0, 0};
};

struct BoneTrack {
    int bone = 0;
    std::vector<BoneKey> keys;
};

// A skeletal animation clip. Bones not mentioned in `tracks` hold their rest pose.
struct Animation {
    std::string name;
    float duration = 0.0f;
    bool loop = false;
    std::vector<BoneTrack> tracks;
    // Sampled pose for this animation (boneCount entries), filled by Model::sample().
    // Keyframes are linearly interpolated in position and slerped in rotation.
};

// A bone of the model skeleton. Rest pose is stored as a local transform relative to the
// parent (the same space the animation keys use) plus a bind-space inverse matrix used for
// skinning (rigid: the vertex is moved by world(bone) * inverse(world_rest(bone))).
struct Bone {
    std::string name;
    int parent = -1;
    Vec3 restPos{0};          // local position (relative to the parent's rest frame)
    Quat restRot{1, 0, 0, 0}; // local rotation
    Mat4 inverseBind = Mat4(1.0f);
};

// .emd: "ENCEMD1" + uint32 submeshCount
// per submesh: uint32 vertCount, uint32 idxCount, uint32 texNameLen, char texName[n],
//              verts: 11 floats (pos3,norm3,uv2,color3), indices: uint32
// followed (optional, version 2 blocks) by:
//   "BONE" + uint32 boneCount
//     per bone: uint32 nameLen, char name[n], int32 parent, 7 floats (restPos3, restRot4)
//   per submesh: uint32 skinnedVertCount, then uint16 bone index per vertex
//   "ANIM" + uint32 animCount
//     per anim: uint32 nameLen, char name[n], float duration, int32 loop, uint32 trackCount
//       per track: uint32 boneIndex, uint32 keyCount
//         per key: float t, 7 floats (pos3, rot4)
struct Model {
    std::string name;
    std::vector<SubMesh> submeshes;
    Vec3 boundsMin{0}, boundsMax{0};
    float boundRadius = 0.0f;
    std::vector<Bone> bones;
    std::vector<Animation> anims;

    void computeBounds();
    // Conservative sphere-in-world frustum test used by the scenery paths.
    bool sphereCull(const Vec3& pos, float scale, const std::vector<Vec4>& planes) const;

    int findBone(const std::string& n) const;
    const Animation* findAnim(const std::string& n) const;
    // Computes the local pose (per bone: pos, rot) of `anim` at time t into `out`
    // (size bones.size()). Loops wrap when the clip is looping.
    void samplePose(const Animation& anim, float t, std::vector<Vec3>& outPos,
                    std::vector<Quat>& outRot) const;
    // Expands a local pose into model-space matrices for every bone.
    void poseToWorld(const std::vector<Vec3>& pos, const std::vector<Quat>& rot,
                     std::vector<Mat4>& outWorld) const;
};

class ModelManager {
public:
    bool init(const std::string& dataDir, class TextureManager* tex);
    const Model* load(const std::string& name);   // "models/foo.emd"
    void draw(const Model* m, const Mat4& model, const Color& tint = Color(1,1,1,1)) const;
    void drawNamed(const std::string& name, const Mat4& model, const Color& tint = Color(1,1,1,1));
    // Draws a skinned model in the given local pose: every vertex is moved by its bone's
    // skinning matrix (world(bone) * inverseBind), the instance matrix is applied on top.
    void drawPose(const Model* m, const std::vector<Mat4>& boneWorld, const Mat4& model,
                  const Color& tint = Color(1,1,1,1));
    // Draws a skinned model posed by the named clip at time t (loops when the clip loops,
    // holds the last frame otherwise). Returns false if the clip is missing.
    bool drawAnim(const Model* m, const std::string& anim, float t, const Mat4& model,
                  const Color& tint = Color(1,1,1,1));
    size_t count() const { return models_.size(); }
    // Drops every cached model and the renderer's address-keyed GL mesh cache. Called when a
    // session has loaded many maps and the model table should be rebuilt from scratch; the
    // pointers handed out by load() become invalid, so renderers must drop their cache in
    // the same breath (done here).
    void clearAll();
private:
    std::string dataDir_;
    class TextureManager* tex_ = nullptr;
    Archive* archive_ = nullptr;
    std::map<std::string, Model> models_;
    bool loadBinary(const std::string& name, Model& m);
    // Skinned output buffers (reused every frame; keyed by vertex count growth only).
    std::vector<float> skinPos_, skinNrm_;
};

} // namespace enc
