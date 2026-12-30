// Bullet 2.75's built-in CProfileManager uses an unsynchronized global
// CProfileNode tree (CurrentNode / Child / Sibling). Because MMS solves
// disjoint constraint islands concurrently on PhysicsParallelPool worker
// threads (see physics_backend.cpp FinishDeferred), Bullet's BT_PROFILE
// calls inside btSequentialImpulseConstraintSolver::solveGroup() race on
// that global tree, leaking ~15-30 MB/min of 64-byte CProfileNode objects
// and risking heap corruption or recursive destructor stack overflow.
//
// Providing no-op definitions for all non-inline members of CProfileNode,
// CProfileIterator, and CProfileManager prevents the linker from pulling
// LinearMath.lib's btQuickprof.obj into targets that link prebuilt
// BULLET275::BULLET275 without BT_NO_PROFILE, making BT_PROFILE zero-cost
// and 100% thread-safe.

#include <LinearMath/btQuickprof.h>

#ifndef BT_NO_PROFILE

CProfileNode::CProfileNode(const char* name, CProfileNode* parent)
    : Name(name),
      TotalCalls(0),
      TotalTime(0.0f),
      StartTime(0),
      RecursionCounter(0),
      Parent(parent),
      Child(nullptr),
      Sibling(nullptr) {}

CProfileNode::~CProfileNode() = default;

CProfileNode* CProfileNode::Get_Sub_Node(const char*) { return this; }
void CProfileNode::CleanupMemory() {}
void CProfileNode::Reset() {}
void CProfileNode::Call() {}
bool CProfileNode::Return() { return true; }

CProfileIterator::CProfileIterator(CProfileNode* start)
    : CurrentParent(start), CurrentChild(nullptr) {}

void CProfileIterator::First() { CurrentChild = nullptr; }
void CProfileIterator::Next() { CurrentChild = nullptr; }
bool CProfileIterator::Is_Done() { return true; }
void CProfileIterator::Enter_Child(int) {}
void CProfileIterator::Enter_Largest_Child() {}
void CProfileIterator::Enter_Parent() {}

CProfileNode CProfileManager::Root("Root", nullptr);
CProfileNode* CProfileManager::CurrentNode = &CProfileManager::Root;
int CProfileManager::FrameCounter = 0;
unsigned long int CProfileManager::ResetTime = 0;

void CProfileManager::Start_Profile(const char*) {}
void CProfileManager::Stop_Profile() {}
void CProfileManager::Reset() {}
void CProfileManager::Increment_Frame_Counter() {}
float CProfileManager::Get_Time_Since_Reset() { return 0.0f; }
void CProfileManager::dumpRecursive(CProfileIterator*, int) {}
void CProfileManager::dumpAll() {}

#endif  // !BT_NO_PROFILE
