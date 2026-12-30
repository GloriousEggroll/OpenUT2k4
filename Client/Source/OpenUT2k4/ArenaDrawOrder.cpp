#include "ArenaDrawOrder.h"
#include "ArenaBakedLight.h"
#include "ArenaEmitters.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSkybox.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "OpenUT2k4.h"
#include "Async/ParallelFor.h"
#include "Components/MeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/DefinePrivateMemberPtr.h"
#include "PrimitiveSceneProxy.h"
#include "RenderingThread.h"
#include "SceneView.h"
#include "SceneViewExtension.h"

// The component can only change it by making its proxy anew, far too slow for something that changes with the view.
UE_DEFINE_PRIVATE_MEMBER_PTR(int16, GArenaTranslucencySortPriority, FPrimitiveSceneProxy, TranslucencySortPriority);

namespace ArenaDrawOrderLocal
{
	/** Numbers of the sky and of the level: those with bDisableSorting and what is solid come first, then the others. */
	constexpr int32 SkyFirst = 1, SkyLast = UArenaDrawOrder::LastInSky - 1, LevelFirst = UArenaDrawOrder::LastInSky + 1, LevelLast = UArenaDrawOrder::LastInLevel - 1;
	/** Of solid mesh particles, and of all other particles (+ the number of solid ones that are drawn before). */
	constexpr int32 SplinterFirst = 240, NumSplinters = 16, ParticleFirst = 256;
	/** How many can have a place in the priorities between DrawSorted and DrawMeshes, and between DrawUnsorted and DrawProjectors. */
	constexpr int32 MaxSorted = -ArenaUE2World::DrawSorted / 2, MaxUnsorted = 99;

#if !UE_BUILD_SHIPPING
	FAutoConsoleCommandWithWorld CmdOrder(TEXT("arena.UE2Order"), TEXT("Logs the order in which the see-through things in view are drawn (development)."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (UArenaDrawOrder* Order = UArenaDrawOrder::Get(World))
		{
			Order->LogNext();
		}
	}));
#endif

	class FExtension final : public FWorldSceneViewExtension
	{
	public:
		FExtension(const FAutoRegister& Auto, UWorld* World)
			: FWorldSceneViewExtension(Auto, World)
		{
		}

		virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override
		{
			const FSceneView* View = Family.Views.Num() > 0 ? Family.Views[0] : nullptr;
			if (UArenaDrawOrder* Order = View && !View->bIsSceneCapture && !View->bIsReflectionCapture ? UArenaDrawOrder::Get(GetWorld()) : nullptr)
			{
				Order->Sort(*View);
			}
		}
	};

	bool WritesDepth(const UMaterialInterface& Material)
	{
		float Value = 0.f;
		return Material.GetScalarParameterValue(FHashedMaterialParameterInfo(ArenaRuntimeContent::WritesDepthName), Value) && Value > 0.5f;
	}

	/** Tells the materials of a component its number (custom primitive data 7, see the header). */
	void SetNumber(UPrimitiveComponent& Comp, int32 Number)
	{
		const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data;
		const float Old = Data.Num() > 7 ? Data[7] : 0.f;
		if (const int32 Change = Number - int32(Old) / 16; Change != 0)
		{
			Comp.SetCustomPrimitiveDataFloat(7, Old + 16.f * Change);
		}
		if (Comp.bRenderCustomDepth)
		{
			Comp.SetCustomDepthStencilValue(Number);
		}
	}

	int32 GetNumber(const UPrimitiveComponent& Comp)
	{
		const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data;
		return Data.Num() > 7 ? int32(Data[7]) / 16 : 0;
	}

	/** Whether UE2 takes the actor of a map.json record for a static one. */
	bool IsStatic(const FJsonObject& Record)
	{
		bool bStatic = false;
		const TSharedPtr<FJsonObject>* Props = nullptr;
		if (Record.TryGetObjectField(TEXT("properties"), Props) && (*Props)->TryGetBoolField(TEXT("bStatic"), bStatic))
		{
			return bStatic;
		}
		const TArray<TSharedPtr<FJsonValue>>* Chain = nullptr;
		if (Record.TryGetArrayField(TEXT("class_chain"), Chain))
		{
			for (const TSharedPtr<FJsonValue>& Class : *Chain)
			{
				const FString Name = Class->AsString();
				bStatic |= Name == TEXT("StaticMeshActor") || Name == TEXT("Decoration") || Name == TEXT("xPickUpBase");
			}
		}
		return bStatic;
	}
}

UArenaDrawOrder* UArenaDrawOrder::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World && UArenaBakedLightSubsystem::IsActive(World) ? World->GetSubsystem<UArenaDrawOrder>() : nullptr;
}

bool UArenaDrawOrder::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UArenaDrawOrder::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (UArenaBakedLightSubsystem::IsActive(&InWorld))
	{
		Extension = FSceneViewExtensions::NewExtension<ArenaDrawOrderLocal::FExtension>(&InWorld);
	}
}

void UArenaDrawOrder::Deinitialize()
{
	Extension.Reset();
	Super::Deinitialize();
}

// ---------------------------------------------------------------------------------------------
// What there is
// ---------------------------------------------------------------------------------------------

void UArenaDrawOrder::AddSurface(UMeshComponent& Comp, int32 Node, TArray<FVector3f>&& Corners)
{
	Add(Comp);
	if (const int32* Index = Known.Find(&Comp))
	{
		Things[*Index].Node = Node;
		Things[*Index].Corners = MoveTemp(Corners);
	}
}

void UArenaDrawOrder::AddActorMesh(UMeshComponent& Comp, const TSharedPtr<FJsonObject>& Record, bool bUnsorted)
{
	FListed& L = Listed.AddDefaulted_GetRef();
	L.Comp = &Comp;
	L.bUnsorted = bUnsorted;
	if (!Record.IsValid() || !Record->TryGetNumberField(TEXT("index"), L.Index))
	{
		L.Index = NextIndex++;
	}
	if (Record.IsValid())
	{
		L.bStatic = ArenaDrawOrderLocal::IsStatic(*Record);
		if (const TSharedPtr<FJsonObject>* Props = nullptr; Record->TryGetObjectField(TEXT("properties"), Props))
		{
			(*Props)->TryGetBoolField(TEXT("bDisableSorting"), L.bUnsorted);
		}
	}
	bNumbered = false;
}

void UArenaDrawOrder::AddFollower(const UMeshComponent& Below, UPrimitiveComponent& Comp)
{
	Add(const_cast<UMeshComponent&>(Below));
	if (const int32* Index = Known.Find(const_cast<UMeshComponent*>(&Below)))
	{
		Things[*Index].Followers.Add(&Comp);
	}
}

void UArenaDrawOrder::AddCarried(const UMeshComponent& Carrier, UPrimitiveComponent& Comp)
{
	UMeshComponent* Below = const_cast<UMeshComponent*>(&Carrier);
	Add(*Below);
	if (!Known.Contains(Below))
	{
		FThing& T = Things.AddDefaulted_GetRef();
		T.Comp = Below;
		T.bOnlyCarries = true;
		Known.Add(Below, Things.Num() - 1);
	}
	Things[Known.FindChecked(Below)].Followers.AddUnique(&Comp);
}

void UArenaDrawOrder::Add(UMeshComponent& Comp)
{
	// (particles, halos and what projectors draw have priorities of their own)
	if (Comp.TranslucencySortPriority % ArenaUE2World::DrawSky != ArenaUE2World::DrawMeshes || Comp.FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson)
	{
		return;
	}
	// (a static mesh shows its solid sections first)
	const bool bInOrder = Comp.IsA<USkinnedMeshComponent>();
	bool bThrough = false, bSolid = false, bSolidFirst = false, bWrites = false;
	TArray<UMaterialInterface*, TInlineAllocator<8>> SolidLater;
	for (int32 i = 0; i < Comp.GetNumMaterials(); ++i)
	{
		UMaterialInterface* Material = Comp.GetMaterial(i);
		if (Material && IsTranslucentBlendMode(Material->GetBlendMode()))
		{
			bThrough = true;
			bWrites |= ArenaDrawOrderLocal::WritesDepth(*Material);
		}
		else
		{
			bSolid = true;
			if (bThrough && bInOrder)
			{
				SolidLater.Add(Material);
			}
			else
			{
				bSolidFirst = true;
			}
		}
	}
	const int32* Index = Known.Find(&Comp);
	if (!Index && !bThrough)
	{
		return;
	}
	if (!Index)
	{
		Index = &Known.Add(&Comp, Things.AddDefaulted());
		Things[*Index].Comp = &Comp;
		bNumbered = false;
	}
	FThing& T = Things[*Index];
	if (T.bOnlyCarries == bThrough)
	{
		T.bOnlyCarries = !bThrough;
		ArenaDrawOrderLocal::SetNumber(Comp, 0);
	}
	T.bMixed = bThrough && bSolid;
	T.bWritesDepth = bWrites;
	T.bSky = AArenaSkybox::SkyOf(Comp) != nullptr;
	if (Comp.bRenderCustomDepth != bWrites)
	{
		Comp.SetRenderCustomDepth(bWrites);
	}
	T.bSolidLater = SolidLater.Num() > 0;
	if (bSolidFirst)
	{
		// (UT2004 has one such mesh, ONSVehicles-A.PRVchassis: from inside its bonnet is seen through the windscreen, from outside the dashboard covers that)
		for (UMaterialInterface* Material : SolidLater)
		{
			if (UMaterialInstanceDynamic* Own = Cast<UMaterialInstanceDynamic>(Material))
			{
				Own->SetScalarParameterValue(TEXT("AfterThrough"), 1.f);
			}
		}
	}
	const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data;
	const float Kind = Data.Num() > 7 ? Data[7] : 0.f, Wanted = FMath::FloorToFloat(Kind) + (T.bSolidLater && !bSolidFirst ? 0.25f : 0.f);
	if (Kind != Wanted)
	{
		Comp.SetCustomPrimitiveDataFloat(7, Wanted);
	}
}

void UArenaDrawOrder::AddEmitter(AArenaEmitter& Emitter)
{
	Emitters.AddUnique(&Emitter);
}

int32 UArenaDrawOrder::TakeSlots(const AArenaEmitter& Emitter, int32 NumParts)
{
	constexpr int32 MaxSlots = 32, MaxPlaces = 512;
	if (Newest.Num() > MaxPlaces)
	{
		for (auto It = Newest.CreateIterator(); It; ++It)
		{
			if (!It->Value.Key.IsValid())
			{
				It.RemoveCurrent();
			}
		}
	}
	const FVector Place = Emitter.GetActorLocation();
	auto& [Last, Next] = Newest.FindOrAdd({ FMath::RoundToInt(Place.X), FMath::RoundToInt(Place.Y), FMath::RoundToInt(Place.Z) });
	const int32 First = Last.IsValid() && Next + NumParts <= MaxSlots ? Next : 0;
	Last = &Emitter;
	Next = First + NumParts;
	return First;
}

void UArenaDrawOrder::NumberParticles(const FVector& Eye)
{
	using namespace ArenaDrawOrderLocal;
	struct FSolid
	{
		double Distance;
		const AArenaEmitter* Emitter;
		int32 Part;
	};
	TArray<FSolid, TInlineAllocator<32>> Solids;
	for (int32 i = Emitters.Num() - 1; i >= 0; --i)
	{
		const AArenaEmitter* Emitter = Emitters[i].Get();
		if (!Emitter)
		{
			Emitters.RemoveAtSwap(i, EAllowShrinking::No);
			continue;
		}
		for (const int32 Part : Emitter->GetSolidParts())
		{
			Solids.Add({ FVector::DistSquared(Emitter->GetMiddle(), Eye), Emitter, Part });
		}
	}
	if (Solids.Num() == 0)
	{
		return;
	}
	const auto IsBefore = [](const AArenaEmitter& A, const AArenaEmitter& B)
	{
		return A.GetFirstSlot() != B.GetFirstSlot() ? A.GetFirstSlot() < B.GetFirstSlot() : &A < &B;
	};
	Solids.Sort([&](const FSolid& A, const FSolid& B)
	{
		return A.Distance != B.Distance ? A.Distance > B.Distance : A.Emitter != B.Emitter ? IsBefore(*A.Emitter, *B.Emitter) : A.Part < B.Part;
	});
	const auto CountBefore = [&](const AArenaEmitter& Emitter, double Distance, int32 Part)
	{
		int32 Num = 0;
		for (const FSolid& S : Solids)
		{
			Num += S.Emitter == &Emitter ? S.Part < Part : S.Distance > Distance || (S.Distance == Distance && IsBefore(*S.Emitter, Emitter));
		}
		return FMath::Min(Num, NumSplinters);
	};
	for (TActorIterator<AArenaEmitter> It(GetWorld()); It; ++It)
	{
		if (It->IsDrawnElsewhere() || It->IsHidden())
		{
			continue;
		}
		const double Distance = FVector::DistSquared(It->GetMiddle(), Eye);
		It->ForEachDrawn([&](int32 Part, UPrimitiveComponent& Comp, AArenaEmitter::EDrawnAs As)
		{
			const int32 Before = CountBefore(**It, Distance, Part);
			// (what blends like a surface is covered by any larger number)
			SetNumber(Comp, As == AArenaEmitter::EDrawnAs::Solid ? SplinterFirst + FMath::Min(Before, NumSplinters - 1)
				: As == AArenaEmitter::EDrawnAs::Surface ? SplinterFirst - 1 + Before : ParticleFirst + Before);
		});
	}
}

void UArenaDrawOrder::Collect()
{
	bCollected = true;
	Zones = UArenaWorldZoneSubsystem::Get(this);
	const TArray<UArenaWorldZoneSubsystem::FNode>& Nodes = Zones->GetNodes();
	Parents.Init(INDEX_NONE, Nodes.Num());
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		for (const int32 Child : { Nodes[i].Back, Nodes[i].Front })
		{
			if (Parents.IsValidIndex(Child))
			{
				Parents[Child] = i;
			}
		}
	}
	Marks.Init(0, 3 * Nodes.Num());
	Steps.Init(0, 3 * Nodes.Num());
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (!It->ActorHasTag(UArenaBakedLightSubsystem::OverlayTag))
		{
			TInlineComponentArray<UMeshComponent*> Meshes(*It);
			for (UMeshComponent* Mesh : Meshes)
			{
				Add(*Mesh);
			}
		}
	}
	// the space of the leaves they touch, all at once
	int32 Surfaces = 0, Writers = 0, Mixed = 0;
	TSet<int32> Ends;
	for (FThing& T : Things)
	{
		T.Node = Nodes.IsValidIndex(T.Node) ? T.Node : INDEX_NONE;
		Surfaces += T.Node != INDEX_NONE;
		Writers += T.bWritesDepth;
		Mixed += T.bMixed;
	}
	for (FThing& T : Things)
	{
		if (Surfaces > 0 && T.Node == INDEX_NONE && T.Comp.IsValid())
		{
			Place(T);
			Ends.Append(T.Ends);
		}
	}
	const TArray<int32> List = Ends.Array();
	TArray<FBox> Boxes;
	Boxes.SetNum(List.Num());
	ParallelFor(List.Num(), [&](int32 i) { Boxes[i] = MakeCell(List[i]); });
	for (int32 i = 0; i < List.Num(); ++i)
	{
		Cells.Add(List[i], Boxes[i]);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("DrawOrder: %d see-through parts of the level, %d meshes (%d also solid), %d of all write depth; %d leaves"), Surfaces, Things.Num() - Surfaces, Mixed, Writers, List.Num());
}

void UArenaDrawOrder::NumberSolids()
{
	using namespace ArenaDrawOrderLocal;
	bNumbered = true;
	for (FThing& T : Things)
	{
		T.Unsorted = 0;
	}
	const auto IsSolid = [this](const FListed& L)
	{
		const int32* Index = Known.Find(L.Comp);
		return !Index || Things[*Index].bOnlyCarries;
	};
	TArray<FListed> Unsorted;
	Listed.RemoveAllSwap([](const FListed& L) { return !L.Comp.IsValid(); }, EAllowShrinking::No);
	for (const FListed& L : Listed)
	{
		if (L.bUnsorted && !IsSolid(L))
		{
			Unsorted.Add(L);
		}
	}
	Unsorted.Sort([](const FListed& A, const FListed& B) { return A.IsBefore(B); });
	Unsorted.SetNum(FMath::Min(Unsorted.Num(), MaxUnsorted));
	NumUnsorted = Unsorted.Num();
	int32 Moving = 0;
	for (int32 i = 0; i < Unsorted.Num(); ++i)
	{
		Things[Known.FindChecked(Unsorted[i].Comp)].Unsorted = i + 1;
		Moving += !Unsorted[i].bStatic;
	}
	// what is solid covers those that were drawn before it: its number is higher
	for (const FListed& L : Listed)
	{
		if (Unsorted.Num() > 0 && IsSolid(L) && !AArenaSkybox::SkyOf(*L.Comp))
		{
			int32 Before = 0;
			for (const FListed& U : Unsorted)
			{
				Before += U.IsBefore(L);
			}
			SetNumber(*L.Comp, LevelFirst + Before + 1);
		}
	}
	// players, items and all else without a place in the list
	if (UMaterialParameterCollectionInstance* Parameters = GetWorld()->GetSubsystem<UArenaBakedLightSubsystem>()->GetParameters())
	{
		Parameters->SetScalarParameterValue(TEXT("SolidOrder"), float(LevelFirst + Moving + 1));
	}
}

void UArenaDrawOrder::Place(FThing& Thing) const
{
	const UMeshComponent& Comp = *Thing.Comp;
	Thing.Box = Thing.bSky ? AArenaSkybox::GetPlacedBounds(Comp).GetBox() : Comp.Bounds.GetBox();
	if (Thing.Node != INDEX_NONE || (Thing.LeavesBox.IsValid && Thing.LeavesBox.Min.Equals(Thing.Box.Min, 1.0) && Thing.LeavesBox.Max.Equals(Thing.Box.Max, 1.0)))
	{
		return;
	}
	Thing.LeavesBox = Thing.Box;
	Thing.Ends.Reset();
	const UArenaWorldZoneSubsystem::FNode* First = Zones->GetNodes().GetData();
	Zones->VisitLeavesIn(Thing.Box, [&Thing, First](const UArenaWorldZoneSubsystem::FNode& Node, int32 Side)
	{
		if (Node.Leaf[Side] >= 0) // (not in solid space)
		{
			Thing.Ends.Add(2 * int32(&Node - First) + Side);
		}
	});
}

// ---------------------------------------------------------------------------------------------
// The space of a leaf
// ---------------------------------------------------------------------------------------------

const FBox& UArenaDrawOrder::GetCell(int32 End)
{
	const FBox* Cell = Cells.Find(End);
	return Cell ? *Cell : Cells.Add(End, MakeCell(End));
}

FBox UArenaDrawOrder::MakeCell(int32 End) const
{
	using FFace = TArray<FVector, TInlineAllocator<16>>;
	// the largest world there can be, cut by the planes of all nodes above
	constexpr double Size = 262144.0 * ArenaUE2World::Scale;
	TArray<FFace> Faces;
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		for (const double Sign : { -Size, Size })
		{
			FFace& Face = Faces.AddDefaulted_GetRef();
			for (int32 i = 0; i < 4; ++i)
			{
				FVector P;
				P[Axis] = Sign;
				P[(Axis + 1) % 3] = i == 1 || i == 2 ? Size : -Size;
				P[(Axis + 2) % 3] = i >= 2 ? Size : -Size;
				Face.Add(P);
			}
		}
	}
	const TArray<UArenaWorldZoneSubsystem::FNode>& Nodes = Zones->GetNodes();
	for (int32 Node = End / 2, Side = End % 2; Nodes.IsValidIndex(Node) && Faces.Num() > 0;)
	{
		const FPlane& Plane = Nodes[Node].Plane;
		const double Sign = Side == 1 ? 1.0 : -1.0;
		TArray<FFace> Left;
		FFace Cut;
		for (const FFace& Face : Faces)
		{
			FFace Rest;
			for (int32 i = 0; i < Face.Num(); ++i)
			{
				const FVector& A = Face[i];
				const FVector& B = Face[(i + 1) % Face.Num()];
				const double DistA = Sign * Plane.PlaneDot(A), DistB = Sign * Plane.PlaneDot(B);
				if (DistA >= 0.0)
				{
					Rest.Add(A);
				}
				if ((DistA >= 0.0) != (DistB >= 0.0))
				{
					Cut.Add(Rest.Add_GetRef(A + (B - A) * (DistA / (DistA - DistB))));
				}
			}
			if (Rest.Num() > 2)
			{
				Left.Add(MoveTemp(Rest));
			}
		}
		if (Cut.Num() > 2)
		{
			FVector X, Y, Middle = FVector::ZeroVector;
			Plane.GetNormal().FindBestAxisVectors(X, Y);
			for (const FVector& P : Cut)
			{
				Middle += P / Cut.Num();
			}
			Cut.Sort([&](const FVector& A, const FVector& B) { return FMath::Atan2((A - Middle) | Y, (A - Middle) | X) < FMath::Atan2((B - Middle) | Y, (B - Middle) | X); });
			Left.Add(MoveTemp(Cut));
		}
		Faces = MoveTemp(Left);
		const int32 Parent = Parents[Node];
		Side = Nodes.IsValidIndex(Parent) && Nodes[Parent].Front == Node ? 1 : 0;
		Node = Parent;
	}
	FBox Box(ForceInit);
	for (const FFace& Face : Faces)
	{
		Box += FBox(Face.GetData(), Face.Num());
	}
	return Box;
}

// ---------------------------------------------------------------------------------------------
// The order of a picture
// ---------------------------------------------------------------------------------------------

bool UArenaDrawOrder::FEye::Sees(const FBox& Box) const
{
	if (!Box.IsValid)
	{
		return false;
	}
	const FVector Middle = Box.GetCenter(), Extent = Box.GetExtent();
	for (const FPlane& Side : Sides)
	{
		if (Side.PlaneDot(Middle) > FMath::Abs(Side.X) * Extent.X + FMath::Abs(Side.Y) * Extent.Y + FMath::Abs(Side.Z) * Extent.Z)
		{
			return false;
		}
	}
	return true;
}

bool UArenaDrawOrder::FEye::Sees(TConstArrayView<FVector3f> Triangles) const
{
	for (int32 i = 0; i + 2 < Triangles.Num(); i += 3)
	{
		bool bOut = false;
		for (const FPlane& Side : Sides)
		{
			bOut |= Side.PlaneDot(FVector(Triangles[i])) > 0.0 && Side.PlaneDot(FVector(Triangles[i + 1])) > 0.0 && Side.PlaneDot(FVector(Triangles[i + 2])) > 0.0;
		}
		if (!bOut)
		{
			return true;
		}
	}
	return false;
}

void UArenaDrawOrder::Walk(const FEye& Eye, TArray<FSeen>& Surfaces, TArray<FSeen>& Meshes)
{
	const TArray<UArenaWorldZoneSubsystem::FNode>& Nodes = Zones->GetNodes();
	const int32 Num = Nodes.Num();
	// marks the way to each: ends of the tree by their number, nodes after them
	++Mark;
	const auto MarkWay = [&](int32 Node)
	{
		for (; Node != INDEX_NONE && Marks[2 * Num + Node] != Mark; Node = Parents[Node])
		{
			Marks[2 * Num + Node] = Mark;
		}
	};
	for (const FSeen& S : Surfaces)
	{
		MarkWay(Things[S.Thing].Node);
	}
	for (const FSeen& S : Meshes)
	{
		for (const int32 End : Things[S.Thing].Ends)
		{
			if (Marks[End] != Mark && Eye.Sees(GetCell(End)))
			{
				Marks[End] = Mark;
				MarkWay(End / 2);
			}
		}
	}
	TArray<int32, TInlineAllocator<256>> Open = { 0 };
	for (int32 Step = 1; Open.Num() > 0;)
	{
		const int32 Next = Open.Pop(EAllowShrinking::No);
		if (Next < 0)
		{
			Steps[~Next] = Step++;
			continue;
		}
		const UArenaWorldZoneSubsystem::FNode& Node = Nodes[Next];
		const int32 Near = Node.Plane.PlaneDot(Eye.Place) > 0.0 ? 1 : 0;
		// (last in, first out: the far side, the node itself, the near side)
		for (const int32 Side : { Near, -1, 1 - Near })
		{
			const int32 Child = Side < 0 ? INDEX_NONE : Side == 1 ? Node.Front : Node.Back;
			if (Side < 0)
			{
				Open.Add(~(2 * Num + Next));
			}
			else if (Nodes.IsValidIndex(Child) ? Marks[2 * Num + Child] == Mark : Marks[2 * Next + Side] == Mark)
			{
				Open.Add(Nodes.IsValidIndex(Child) ? Child : ~(2 * Next + Side));
			}
		}
	}
	for (FSeen& S : Surfaces)
	{
		S.Step = Steps[2 * Num + Things[S.Thing].Node];
	}
	for (FSeen& S : Meshes)
	{
		S.Step = 0;
		for (const int32 End : Things[S.Thing].Ends)
		{
			S.Step = Marks[End] == Mark ? FMath::Max(S.Step, Steps[End]) : S.Step;
		}
		S.Step = S.Step > 0 ? S.Step : MAX_int32;
	}
}

void UArenaDrawOrder::Arrange(const FEye& Eye, bool bSky, TArray<int32>& OutOrder)
{
	TArray<FSeen> Surfaces, Meshes;
	for (int32 i = 0; i < Things.Num(); ++i)
	{
		FThing& T = Things[i];
		UMeshComponent* Comp = T.Comp.Get();
		if (T.bSky != bSky || !Comp || !Comp->SceneProxy || !Comp->IsVisible() || T.Unsorted > 0)
		{
			continue;
		}
		if (Comp->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson)
		{
			ArenaDrawOrderLocal::SetNumber(*Comp, 0); // (by now in the player's hands, drawn after all others)
			continue;
		}
		if (T.Node == INDEX_NONE || !T.Box.IsValid)
		{
			T.Box = bSky ? AArenaSkybox::GetPlacedBounds(*Comp).GetBox() : Comp->Bounds.GetBox();
		}
		if (Eye.Sees(T.Box) && (T.Node == INDEX_NONE || Eye.Sees(T.Corners)))
		{
			FSeen& S = (T.Node != INDEX_NONE ? Surfaces : Meshes).AddDefaulted_GetRef();
			S.Thing = i;
			S.Middle = T.Box.GetCenter();
			S.Distance = FVector::DistSquared(S.Middle, Eye.Place);
		}
	}
	if (Surfaces.Num() > 0)
	{
		for (const FSeen& S : Meshes)
		{
			Place(Things[S.Thing]);
		}
		Walk(Eye, Surfaces, Meshes);
		Surfaces.Sort([](const FSeen& A, const FSeen& B) { return A.Step != B.Step ? A.Step < B.Step : A.Thing < B.Thing; });
	}
	Meshes.Sort([](const FSeen& A, const FSeen& B) { return A.Distance != B.Distance ? A.Distance > B.Distance : A.Thing < B.Thing; });
	int32 Last = INDEX_NONE;
	for (const FSeen& S : Surfaces)
	{
		if (const int32 Node = Things[S.Thing].Node; Node != Last)
		{
			Last = Node;
			const FPlane& Plane = Zones->GetNodes()[Node].Plane;
			const bool bFront = Plane.PlaneDot(Eye.Place) > 0.0;
			int32 Left = 0;
			for (int32 i = 0; i < Meshes.Num(); ++i)
			{
				const FSeen& M = Meshes[i];
				if (M.Step < S.Step && (Plane.PlaneDot(M.Middle) > 0.0) != bFront)
				{
					OutOrder.Add(M.Thing);
				}
				else
				{
					Meshes[Left++] = Meshes[i];
				}
			}
			Meshes.SetNum(Left, EAllowShrinking::No);
		}
		OutOrder.Add(S.Thing);
	}
	for (const FSeen& M : Meshes)
	{
		OutOrder.Add(M.Thing);
	}
}

void UArenaDrawOrder::Sort(const FSceneView& View)
{
	using namespace ArenaDrawOrderLocal;
	if (!bCollected)
	{
		Collect();
	}
	for (int32 i = Things.Num() - 1; i >= 0; --i)
	{
		if (!Things[i].Comp.IsValid())
		{
			Known.Remove(Things[i].Comp);
			Things.RemoveAtSwap(i, EAllowShrinking::No);
			if (Things.IsValidIndex(i))
			{
				Known.Add(Things[i].Comp, i);
			}
		}
	}
	if (!bNumbered)
	{
		NumberSolids();
	}

	struct FChange
	{
		FPrimitiveSceneProxy* Proxy;
		int16 Priority;
	};
	TArray<FChange> Changes;
	const auto Set = [&](int32 Index, int32 Priority, int32 Number)
	{
		FThing& T = Things[Index];
		if (!T.bOnlyCarries)
		{
			SetNumber(*T.Comp, Number);
		}
		if (T.Comp->SceneProxy && !T.bOnlyCarries)
		{
			Changes.Add({ T.Comp->SceneProxy, int16(Priority) });
		}
		for (int32 i = T.Followers.Num() - 1; i >= 0; --i)
		{
			if (UPrimitiveComponent* Follower = T.Followers[i].Get(); !Follower)
			{
				T.Followers.RemoveAtSwap(i, EAllowShrinking::No);
			}
			else if (Follower->SceneProxy)
			{
				SetNumber(*Follower, Number);
				Changes.Add({ Follower->SceneProxy, int16(Priority + 1) });
			}
		}
	};

	if (bLog)
	{
		for (const FThing& T : Things)
		{
			if (T.Unsorted > 0)
			{
				UE_LOG(LogOpenUT2k4, Log, TEXT("DrawOrder: not sorted: %d %s%s"), LevelFirst + T.Unsorted, T.bWritesDepth ? TEXT("D ") : TEXT(""), *GetNameSafe(T.Comp->GetOwner()));
			}
		}
		TMap<int32, int32> Solids;
		for (const FListed& L : Listed)
		{
			if (L.Comp.IsValid() && !Known.Contains(L.Comp))
			{
				++Solids.FindOrAdd(GetNumber(*L.Comp));
			}
		}
		for (const TPair<int32, int32>& Solid : Solids)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("DrawOrder: %d solid meshes with number %d"), Solid.Value, Solid.Key);
		}
	}
	const AArenaSkybox* Sky = nullptr;
	for (int32 i = 0; i < Things.Num(); ++i)
	{
		const FThing& T = Things[i];
		Sky = T.bSky && !Sky ? AArenaSkybox::SkyOf(*T.Comp) : Sky;
		if (T.Unsorted > 0)
		{
			Set(i, ArenaUE2World::DrawUnsorted + 2 * T.Unsorted + (T.bSky ? ArenaUE2World::DrawSky : 0), T.bSky ? SkyFirst : LevelFirst + T.Unsorted);
		}
	}
	for (const bool bSky : { true, false })
	{
		if (bSky && !Sky)
		{
			continue;
		}
		// (what is in the sky zone is drawn turned back, much larger and around the camera)
		FEye Eye;
		Eye.Place = bSky ? Sky->GetEye().GetLocation() : View.ViewLocation;
		for (const FPlane& Side : View.ViewFrustum.Planes)
		{
			const FVector Normal = bSky ? Sky->GetEye().GetRotation().RotateVector(Side.GetNormal()) : Side.GetNormal();
			Eye.Sides.Add(FPlane(Normal, (Normal | Eye.Place) - Side.PlaneDot(View.ViewLocation) / (bSky ? AArenaSkybox::Distance : 1.0)));
		}
		TArray<int32> Order;
		Arrange(Eye, bSky, Order);
		// a new number after each that writes depth, and before and after solid sections that cover what comes before them
		TArray<int32> Numbers;
		const int32 First = bSky ? SkyFirst + 1 : LevelFirst + NumUnsorted + 2, Limit = bSky ? SkyLast : LevelLast;
		int32 Number = First;
		bool bUsed = false;
		for (const int32 Index : Order)
		{
			const FThing& T = Things[Index];
			Number += T.bMixed && bUsed;
			Numbers.Add(Number);
			bUsed = !(T.bWritesDepth || T.bSolidLater);
			Number += !bUsed;
		}
		// (neighbours share one if there are too many)
		const double Share = Number > Limit ? double(Limit - First) / (Number - First) : 1.0;
		for (int32 i = 0; i < Order.Num(); ++i)
		{
			Set(Order[i], ArenaUE2World::DrawSorted + 2 * FMath::Min(i, MaxSorted - 1) + (bSky ? ArenaUE2World::DrawSky : 0), First + int32((Numbers[i] - First) * Share));
		}
		if (bLog)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("DrawOrder: %s from %s, %d in view"), bSky ? TEXT("sky") : TEXT("level"), *Eye.Place.ToCompactString(), Order.Num());
			for (int32 i = 0; i < Order.Num(); ++i)
			{
				const FThing& T = Things[Order[i]];
				UE_LOG(LogOpenUT2k4, Log, TEXT("DrawOrder:  %3d number %3d %s%s%s node %d at %s, %.0f away, %d leaves: %s"), i, GetNumber(*T.Comp), T.bWritesDepth ? TEXT("D") : TEXT("-"), T.bMixed ? TEXT("M") : TEXT("-"),
					T.bSolidLater ? TEXT("L") : TEXT("-"), T.Node, *(T.Box.GetCenter() / ArenaUE2World::Scale).ToCompactString(), FVector::Dist(T.Box.GetCenter(), Eye.Place) / ArenaUE2World::Scale, T.Ends.Num(), *GetNameSafe(T.Comp->GetOwner()));
			}
		}
	}
	bLog = false;
	NumberParticles(View.ViewLocation);
	if (Changes.Num() > 0)
	{
		ENQUEUE_RENDER_COMMAND(ArenaDrawOrder)([Changes = MoveTemp(Changes)](FRHICommandListImmediate&)
		{
			for (const FChange& Change : Changes)
			{
				Change.Proxy->*GArenaTranslucencySortPriority = Change.Priority;
			}
		});
	}
}
