#pragma once
#include "common.hpp"

namespace enc {

class Archive;

struct Vertex { Vec3 pos, normal, uv, color; };

struct SubMesh {
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
    std::string texture;
};

// .emd: "ENCEMD1" + uint32 submeshCount
// per submesh: uint32 vertCount, uint32 idxCount, uint32 texNameLen, char texName[n],
//              verts: 11 floats (pos3,norm3,uv2,color3), indices: uint32
struct Model {
    std::string name;
    std::vector<SubMesh> submeshes;
    Vec3 boundsMin{0}, boundsMax{0};
    void computeBounds();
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
