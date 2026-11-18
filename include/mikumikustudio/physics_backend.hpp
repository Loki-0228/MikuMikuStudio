#pragma once
class btDiscreteDynamicsWorld;
namespace mikumikustudio::physics_backend {
enum class Engine { Bullet3, Bullet275 };
void Select(Engine engine);
Engine Selected();
const wchar_t* Name();
bool Step(btDiscreteDynamicsWorld& world,float seconds);
void Release(btDiscreteDynamicsWorld& world);
}
