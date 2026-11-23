#pragma once
#include <string>
#include <vector>
namespace mikumikustudio {
class MMDApp;
namespace deformed_mesh_capture { struct Mesh; }
namespace mmv4mms {
void Initialize(MMDApp*);
void Shutdown();
void ClearScene();
void Forget(const void*);
void ProjectOpened(MMDApp*,const wchar_t*);
void ProjectSaved(MMDApp*,const wchar_t*);
void DeviceLost();
void RefreshLanguage(MMDApp*);
bool Active();
bool BeginMeshSampling(std::string& error);
void EndMeshSampling() noexcept;
bool ReadMeshSample(std::vector<deformed_mesh_capture::Mesh>& meshes, std::string& error);
bool CommitMeshBake(const std::vector<const void*>& objects, int first, int last, std::string& error);
// 0: optional renderer inactive; 1: completed frame; -1: current frame failed.
int Render(MMDApp*,const float world[16]);
bool Present(MMDApp*);
}
}
