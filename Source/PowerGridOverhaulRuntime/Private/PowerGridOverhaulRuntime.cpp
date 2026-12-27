#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "FGCircuit.h"
#include "UObject/UnrealType.h"
#include "FGPowerCircuit.h"
#include "FGPowerConnectionComponent.h"
#include "FGCircuitSubsystem.h"
#include "Patching/NativeHookManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogPowerGridOverhaul, Log, All);

namespace PGO
{
using Node = UFGCircuitConnectionComponent;
using Grid = UFGPowerCircuit;
using Sub = AFGCircuitSubsystem;

// Resolve the cooked fields on this build, including bit masks. Never infer an
// offset from a neighbouring field. No game objects are modified by this check.
using Connections=TArray<TObjectPtr<Node>>;
using CircuitMap=TMap<int32,TObjectPtr<UFGCircuit>>;
struct FGridFields
{
    FArrayProperty *Members=nullptr, *Hidden=nullptr;
    FMapProperty* Map=nullptr;
    FIntProperty *GridID=nullptr, *NodeID=nullptr;
    FBoolProperty *Rebuild=nullptr, *Changed=nullptr, *Fuse=nullptr, *Power=nullptr;

    static bool Objects(FProperty* Inner,UClass* Class)
    {
        const auto* P=CastField<FObjectProperty>(Inner);
        return P && P->PropertyClass==Class && P->ArrayDim==1 && P->GetSize()==sizeof(TObjectPtr<UObject>);
    }
    static bool List(FArrayProperty* P)
    {
        return P && P->ArrayDim==1 && P->GetSize()==sizeof(Connections) && Objects(P->Inner,Node::StaticClass());
    }
    static bool Flag(FBoolProperty* P) { return P && P->ArrayDim==1 && P->GetSize()==1; }
    static bool Integer(FIntProperty* P) { return P && P->ArrayDim==1 && P->GetSize()==sizeof(int32); }
    const TCHAR* Resolve()
    {
        Members=FindFProperty<FArrayProperty>(UFGCircuit::StaticClass(),TEXT("mComponents"));
        Hidden=FindFProperty<FArrayProperty>(Node::StaticClass(),TEXT("mHiddenConnections"));
        if (!List(Members)) return TEXT("mComponents");
        if (!List(Hidden)) return TEXT("mHiddenConnections");
        Map=FindFProperty<FMapProperty>(Sub::StaticClass(),TEXT("mCircuits"));
        if (!Map || Map->ArrayDim!=1 || Map->GetSize()!=sizeof(CircuitMap) ||
            !Integer(CastField<FIntProperty>(Map->KeyProp)) || !Objects(Map->ValueProp,UFGCircuit::StaticClass()))
            return TEXT("mCircuits");
        GridID=FindFProperty<FIntProperty>(UFGCircuit::StaticClass(),TEXT("mCircuitID"));
        NodeID=FindFProperty<FIntProperty>(Node::StaticClass(),TEXT("mCircuitID"));
        if (!Integer(GridID) || !Integer(NodeID)) return TEXT("mCircuitID");
        Rebuild=FindFProperty<FBoolProperty>(UFGCircuit::StaticClass(),TEXT("mNeedFullRebuild"));
        Changed=FindFProperty<FBoolProperty>(UFGCircuit::StaticClass(),TEXT("mHasChanged"));
        Fuse=FindFProperty<FBoolProperty>(Grid::StaticClass(),TEXT("mIsFuseTriggered"));
        Power=FindFProperty<FBoolProperty>(Grid::StaticClass(),TEXT("mHasPower"));
        if (!Flag(Rebuild) || !Flag(Changed) || !Flag(Fuse) || !Flag(Power)) return TEXT("power or dirty flags");
        return nullptr;
    }
};
static FGridFields Fields;
static Connections& MembersOf(Grid* G) { return *Fields.Members->ContainerPtrToValuePtr<Connections>(G); }
static const Connections& HiddenOf(Node* P) { return *Fields.Hidden->ContainerPtrToValuePtr<Connections>(P); }
static int32 CircuitID(Node* P) { return Fields.NodeID->GetPropertyValue_InContainer(P); }
static int32 CircuitID(Grid* G) { return Fields.GridID->GetPropertyValue_InContainer(G); }
static UFGCircuit* Lookup(Sub* S,int32 ID)
{
    const CircuitMap* M=Fields.Map->ContainerPtrToValuePtr<CircuitMap>(S);
    return M->FindRef(ID).Get();
}

constexpr int32 MinMembers = 1024;
constexpr int32 MaxBranch = 8;
constexpr int32 MaxEdges = 64;
static TAutoConsoleVariable<int32> Mode(TEXT("pgo.Mode"), 1,
    TEXT("0: original, 1: prefer small detached branches, 2: report only"));
static TAutoConsoleVariable<int32> Trace(TEXT("pgo.Trace"), 0,
    TEXT("Log candidate splits and reasons for deferring to the game"));
struct Cut
{
    TWeakObjectPtr<Sub> System;
    TWeakObjectPtr<Grid> Circuit;
    TWeakObjectPtr<Node> A, B;
    int32 ID = INDEX_NONE;
    int32 Count = 0;
    uint64 Frame = 0;
};
// One candidate only. Any intervening structural edit invalidates the previous hint.
static Cut Pending;
static bool Busy = false;
static uint64 Revision = 0;
static void Invalidate()
{
    ++Revision;
    Pending = Cut{};
}
static bool Solo(Sub* S)
{
    UWorld* W = IsValid(S) ? S->GetWorld() : nullptr;
    return W && W->IsGameWorld() && W->HasBegunPlay() && W->GetTimeSeconds()>1.0 && !W->bIsTearingDown &&
        W->GetNetMode()==NM_Standalone && S->HasAuthority();
}
static bool Read(Node* P, int32 ID, TArray<Node*>& Next)
{
    if (!IsValid(P) || CircuitID(P)!=ID || !P->IsA<UFGPowerConnectionComponent>() ||
        !IsValid(P->GetOwner()) || !P->IsRegistered()) return false;
    Next.Reset();
    P->GetConnections(Next);
    Next.Append(HiddenOf(P));
    return Next.Num()==P->GetNumConnections()+HiddenOf(P).Num();
}
enum class Result { Closed, TooBig, Reject };
static Result Explore(Node* Start, Node* Other, int32 ID, TArray<Node*>& Side)
{
    Side.Reset();
    Side.Add(Start);
    TArray<Node*> Next;
    int32 Budget = MaxEdges;
    for (int i=0; i<Side.Num(); ++i)
    {
        Node* P = Side[i];
        if (!Read(P,ID,Next) || Next.IsEmpty()) return Result::Reject;
        Budget -= Next.Num();
        if (Budget<0) return Result::TooBig;
        for (Node* N : Next)
        {
            if (!IsValid(N) || N==Other || N==P || CircuitID(N)!=ID) return Result::Reject;
            Side.AddUnique(N);
            if (Side.Num()>MaxBranch) return Result::TooBig;
        }
    }
    return Side.Num()>=2 ? Result::Closed : Result::Reject;
}

// Certify the post-cut partition in both directions. Do this only for an apparent
// tiny island, never on an ordinary connected update or a leaf removal.
static const TCHAR* Verify(Grid* G, Node* Main, const TArray<Node*>& Side, int32& Seed)
{
    const auto& Members = MembersOf(G);
    int32 Count = Members.Num();
    if (Side.Num()*2>=Count || Side.Contains(Members[0].Get())) return TEXT("already-small");
    TMap<Node*,int32> Index;
    Index.Reserve(Count);
    for (int32 i=0; i<Count; ++i)
    {
        Node* P = Members[i].Get();
        if (!IsValid(P) || CircuitID(P)!=CircuitID(G)) return TEXT("member-id");
        Index.Add(P,i);
    }
    if (Index.Num()!=Count || !Index.Contains(Main)) return TEXT("member-list");
    Seed=Count;
    TBitArray<> Seen(false,Count);
    TArray<Node*> Order;
    Order.Reserve(Count);
    for (Node* P : Side)
    {
        const int32* Idx = Index.Find(P);
        if (!Idx) return TEXT("seed-not-listed");
        Seen[*Idx]=true;
        Seed=FMath::Min(Seed,*Idx);
        Order.Add(P);
    }
    Seen[Index.FindChecked(Main)]=true;
    Order.Add(Main);
    TMap<uint64,int32> Balance;
    Balance.Reserve(Count);
    TArray<Node*> Next;
    for (int32 i=0; i<Order.Num(); ++i)
    {
        Node* P = Order[i];
        // Only the detached side will move. A stationary bridge or a streamed
        // main-grid component does not by itself imply an invalid partition.
        if (!IsValid(P->GetOwner())) return TEXT("missing-owner");
        if (i<Side.Num() && P->GetOwner()->IsA<AFGBuildableCircuitBridge>()) return TEXT("branch-bridge");
        Next.Reset();
        P->GetConnections(Next);
        Next.Append(HiddenOf(P));
        if (Next.IsEmpty()) return TEXT("empty-adjacency");
        int32 A = Index.FindChecked(P);
        for (Node* N : Next)
        {
            const int32* B = Index.Find(N);
            if (!B || *B==A) return TEXT("foreign-or-self");
            if ((i<Side.Num())!=Side.Contains(N)) return TEXT("cross-edge");
            const uint64 Key = (uint64(FMath::Min(A,*B))<<32) | uint32(FMath::Max(A,*B));
            int32& Delta = Balance.FindOrAdd(Key);
            Delta += A<*B ? 1 : -1;
            if (!Seen[*B])
            {
                Seen[*B]=true;
                Order.Add(N);
            }
        }
    }
    if (Order.Num()!=Count) return TEXT("disconnected-main");
    for (const auto& Pair : Balance) if (Pair.Value!=0) return TEXT("asymmetric");
    return Seed>0 && Seed<Count ? nullptr : TEXT("seed-range");
}

static void OnCut(Sub* S, Node* A, Node* B)
{
    Invalidate();
    if (Busy || !Mode.GetValueOnGameThread() || !Solo(S) || !IsValid(A) || !IsValid(B) || A==B) return;
    int32 ID=CircuitID(A);
    if (ID==INDEX_NONE || CircuitID(B)!=ID) return;
    Grid* G=Cast<Grid>(Lookup(S,ID));
    if (!IsValid(G) || MembersOf(G).Num()<MinMembers) return;
    if (Trace.GetValueOnGameThread())
        UE_LOG(LogPowerGridOverhaul,Display,TEXT("cut id=%d n=%d dirty=%d changed=%d"),ID,MembersOf(G).Num(),int(Fields.Rebuild->GetPropertyValue_InContainer(G)),int(Fields.Changed->GetPropertyValue_InContainer(G)));
    if (Fields.Rebuild->GetPropertyValue_InContainer(G) || Fields.Changed->GetPropertyValue_InContainer(G) || Fields.Fuse->GetPropertyValue_InContainer(G) || !Fields.Power->GetPropertyValue_InContainer(G)) return;
    Pending={S,G,A,B,ID,MembersOf(G).Num(),GFrameCounter};
}
static const TCHAR* Select(Sub* S, int32 ID, const Cut& Hint, int32& Size)
{
    Grid* G=Hint.Circuit.Get();
    Node* A=Hint.A.Get();
    Node* B=Hint.B.Get();
    const int32 Setting=Mode.GetValueOnGameThread();
    if (!Solo(S) || (Setting!=1 && Setting!=2) || GFrameCounter-Hint.Frame>2 ||
        !G || !A || !B || Lookup(S,ID)!=G || CircuitID(G)!=ID ||
        MembersOf(G).Num()!=Hint.Count || G->GetWorld()!=S->GetWorld() ||
        CircuitID(A)!=ID || CircuitID(B)!=ID || Fields.Fuse->GetPropertyValue_InContainer(G) ||
        !Fields.Power->GetPropertyValue_InContainer(G)) return TEXT("stale-or-leaf");
    uint64 StartRevision=Revision;
    TArray<Node*> Side;
    Result Status=Explore(A,B,ID,Side);
    if (Status==Result::TooBig)
    {
        Swap(A,B);
        Status=Explore(A,B,ID,Side);
    }
    if (Status!=Result::Closed) return TEXT("connected-or-unsupported");
    Size=Side.Num();
    int32 Seed=INDEX_NONE;
    if (const TCHAR* Reason=Verify(G,B,Side,Seed)) return Reason;
    if (Revision!=StartRevision || G!=Hint.Circuit.Get() || Lookup(S,ID)!=G ||
        MembersOf(G).Num()!=Hint.Count) return TEXT("reentry");
    if (Setting==2) return TEXT("audit");
    // Stable move. Vanilla immediately consumes the array and owns all subsequent changes.
    auto& Members=MembersOf(G);
    auto First=Members[Seed];
    for (int i=Seed; i>0; --i) Members[i]=Members[i-1];
    Members[0]=First;
    return TEXT("prefer-small");
}

static void (*Setup)()=nullptr;
// Explicit instantiation resolves the SDK private member without offsets or byte patches.
template<auto Rebuild> struct Hooks
{
    static void Install()
    {
        SUBSCRIBE_METHOD(AFGCircuitSubsystem::DisconnectComponents, [](auto& C,Sub* S,Node* A,Node* B){
            if (IsInGameThread()) OnCut(S,A,B);
            C(S,A,B);
        });
        SUBSCRIBE_METHOD(AFGCircuitSubsystem::ConnectComponents, [](auto& C,Sub* S,Node* A,Node* B){
            if (IsInGameThread()) Invalidate();
            C(S,A,B);
        });
        SUBSCRIBE_METHOD(AFGCircuitSubsystem::RemoveComponent, [](auto& C,Sub* S,Node* P){
            if (IsInGameThread()) Invalidate();
            C(S,P);
        });
        SUBSCRIBE_METHOD(AFGCircuitSubsystem::SetCircuitBridgesModified, [](auto& C,Sub* S){
            if (IsInGameThread()) Invalidate();
            C(S);
        });
        using H=HookInvoker<decltype(Rebuild),Rebuild>;
        H::InstallHook(TEXT("AFGCircuitSubsystem::RebuildCircuit"));
        H::AddHandlerBefore([](auto& C,Sub* S,int32 ID){
            if (!IsInGameThread() || Busy || Pending.ID!=ID || Pending.System.Get()!=S) { C(S,ID);return; }
            const Cut Hint=Pending;
            Invalidate();
            TGuardValue<bool> Guard(Busy,true);
            int32 Size=0;
            const double T0=FPlatformTime::Seconds();
            const TCHAR* Decision=Select(S,ID,Hint,Size);
            const double T1=FPlatformTime::Seconds();
            C(S,ID);
            if (Trace.GetValueOnGameThread())
                UE_LOG(LogPowerGridOverhaul,Display,TEXT("id=%d n=%d side=%d decision=%s plan_ms=%.4f full_ms=%.4f"),
                    ID,Hint.Count,Size,Decision,(T1-T0)*1000.,(FPlatformTime::Seconds()-T0)*1000.);
        });
        FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld*,bool,bool){Invalidate();});
    }
    static inline bool Registered=(Setup=Install,true);
};
template struct Hooks<&AFGCircuitSubsystem::RebuildCircuit>;
}

class FPowerGridOverhaulRuntimeModule final : public IModuleInterface
{
    void StartupModule() override
    {
        if (IsRunningCommandlet() || IsRunningDedicatedServer()) return;
        if (FParse::Param(FCommandLine::Get(),TEXT("PGOTrace"))) PGO::Trace.AsVariable()->Set(1,ECVF_SetByCommandline);
        if (FParse::Param(FCommandLine::Get(),TEXT("PGOAudit"))) PGO::Mode.AsVariable()->Set(2,ECVF_SetByCommandline);
        if (const TCHAR* Mismatch=PGO::Fields.Resolve())
        {
            UE_LOG(LogPowerGridOverhaul,Warning,TEXT("Original circuit handling: incompatible property %s"),Mismatch);
            return;
        }
        if (PGO::Setup) { PGO::Setup(); UE_LOG(LogPowerGridOverhaul,Display,TEXT("0.1.1 fields verified; standalone optimization only")); }
        else UE_LOG(LogPowerGridOverhaul,Error,TEXT("No hooks installed"));
    }
};
IMPLEMENT_MODULE(FPowerGridOverhaulRuntimeModule, PowerGridOverhaulRuntime)
