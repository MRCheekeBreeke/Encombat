#pragma once
namespace enc {
class Renderer; class TextureManager; class ModelManager; class AudioEngine;
class PhysicsWorld; class ParticleSystem; class Ballistics; class Console;
class Script; class Game; class Window;
extern Renderer* g_renderer;
extern TextureManager* g_textureManager;
extern ModelManager* g_modelManager;
extern AudioEngine* g_audio;
extern PhysicsWorld* g_physics;
extern ParticleSystem* g_particles;
extern Ballistics* g_ballistics;
extern Console* g_console;
extern Script* g_script;
extern Game* g_game;
extern Window* g_window;
extern void* g_gameText;
}
