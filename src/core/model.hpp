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
    void prepare();
};

// .emd: "ENCEMD1" + uint32 submeshCount
// per submesh: uint32 vertCount, uint32 idxCount, uint32 texNameLen, char texName[n],
//              verts: 11 floats (pos3,norm3,uv2,color3), indices: uint32
struct Model {
    std::string name;
    std::vector<SubMesh> submeshes;
    Vec3 boundsMin{0}, boundsMax{0};
    float boundRadius = 0.0f;
    void computeBounds();
    // Conservative sphere-in-world frustum test used by the scenery paths.
    bool sphereCull(const Vec3& pos, float scale, const std::vector<Vec4>& planes) const;
};

class ModelManager {
public:
    bool init(const std::string& dataDir, class TextureManager* tex);
    const Model* load(const std::string& name);   // "models/foo.emd"
    void draw(const Model* m, const Mat4& model, const Color& tint = Color(1,1,1,1)) const;
    void drawNamed(const std::string& name, const Mat4& model, const Color& tint = Color(1,1,1,1));
    size_t count() const { return models_.size(); }
private:
    std::string dataDir_;
    class TextureManager* tex_ = nullptr;
    Archive* archive_ = nullptr;
    std::map<std::string, Model> models_;
    bool loadBinary(const std::string& name, Model& m);
};

} // namespace enc
