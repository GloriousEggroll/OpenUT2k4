// UScript VM self tests (-UScriptTest): load the stock packages and run stock UT2004 script functions with known
// results. The packages come from the player's install; nothing from UT2004 is part of the build.

#include "UScriptCore.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptRuntime.h"
#include "UScriptWorld.h"
#include "ArenaUScript.h"
#include "HAL/PlatformTime.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/App.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/StringOutputDevice.h"
#include "UScriptBridge.h"
#include "../Net/UE2NetConnection.h"
#include "../Net/UE2NetModMenus.h"
#include "../Net/UE2NetPackageMap.h"
#include "../Net/UE2NetScriptHUD.h"
#include "../Net/UE2ServerCodec.h"

namespace
{
	struct FUSTest
	{
		int32 Passed = 0;
		int32 Failed = 0;

		void Check(bool bOk, const FString& Name, const FString& Detail = FString())
		{
			if (bOk)
			{
				++Passed;
				UE_LOG(LogUScript, Display, TEXT("UScriptTest PASS %s %s"), *Name, *Detail);
			}
			else
			{
				++Failed;
				UE_LOG(LogUScript, Error, TEXT("UScriptTest FAIL %s %s"), *Name, *Detail);
			}
		}

		void Eq(const FString& Name, const FString& Got, const FString& Want)
		{
			Check(Got == Want, Name, FString::Printf(TEXT("got \"%s\" want \"%s\""), *Got, *Want));
		}
		void Eq(const FString& Name, int32 Got, int32 Want)
		{
			Check(Got == Want, Name, FString::Printf(TEXT("got %d want %d"), Got, Want));
		}
		void Near(const FString& Name, float Got, float Want, float Tol = 0.001f)
		{
			Check(FMath::Abs(Got - Want) <= Tol, Name, FString::Printf(TEXT("got %f want %f"), Got, Want));
		}
	};

	FUSClass* Cls(const TCHAR* Path)
	{
		FString Err;
		FUSClass* C = FUSRuntime::Get().FindClass(Path, &Err);
		if (!C)
		{
			UE_LOG(LogUScript, Error, TEXT("UScriptTest: class %s: %s"), Path, *Err);
		}
		return C;
	}

	FUSFunction* Func(FUSClass* C, const TCHAR* Name)
	{
		return C ? C->FindFunction(Name) : nullptr;
	}

	/** Calls Class.Function on the class default object (static and simulated helper functions). */
	struct FCall
	{
		FUSClass* C;
		FUSFunction* F;
		FUSParms P;
		FCall(const TCHAR* ClassPath, const TCHAR* FuncName) : C(Cls(ClassPath)), F(Func(C, FuncName)), P(F) {}
		bool Ok() const { return C && F; }
		void Go(FUSObject* On = nullptr) { if (Ok()) { P.Call(On ? On : C->GetDefaultObject()); } }
	};
}

void USRunSelfTests(int32& OutPassed, int32& OutFailed)
{
	FUSTest T;
	FString Err;
	const double T0 = FPlatformTime::Seconds();
	T.Check(ArenaUScript::EnsureRuntime(&Err), TEXT("runtime"), Err);
	if (!FUSRuntime::Get().IsInitialized())
	{
		OutPassed = T.Passed;
		OutFailed = T.Failed;
		return;
	}
	FUSRuntime& RT = FUSRuntime::Get();
	UE_LOG(LogUScript, Display, TEXT("UScriptTest: runtime up in %.1f ms"), (FPlatformTime::Seconds() - T0) * 1000.0);

	{
		auto Seconds = [](FUSObject* Sound)
		{
			FCall Query(TEXT("Engine.Actor"), TEXT("GetSoundDuration"));
			Query.P.Object(Sound);
			Query.Go();
			return Query.P.ReturnFloat();
		};
		T.Near(TEXT("sound duration for None"), Seconds(nullptr), 0.f);
		auto LoadAs = [](const TCHAR* Path, FUSClass* Type)
		{
			FCall Load(TEXT("Core.Object"), TEXT("DynamicLoadObject"));
			Load.P.Str(Path).Object(Type).Bool(true);
			Load.Go();
			return Load.P.ReturnObject();
		};
		FUSClass* Object = Cls(TEXT("Core.Object"));
		T.Check(LoadAs(TEXT("Core.Package"), Object) == Cls(TEXT("Core.Package")),
			TEXT("dynamic loading finds native classes through Object"));
		T.Check(!LoadAs(TEXT("Engine.Actor"), Cls(TEXT("Engine.Texture"))),
			TEXT("dynamic loading rejects an incompatible class"));
		if (!RT.FindPackageFile(TEXT("GeoThermalTextures")).IsEmpty())
		{
			FUSObject* Texture = LoadAs(TEXT("GeoThermalTextures.GeoWallA"), Cls(TEXT("Engine.Texture")));
			auto Read = [Texture](const TCHAR* Key)
			{
				if (!Texture) return FString();
				FCall Query(TEXT("Core.Object"), TEXT("GetPropertyText"));
				Query.P.Str(Key);
				Query.Go(Texture);
				return Query.P.ReturnStr();
			};
			const int32 Width = FCString::Atoi(*Read(TEXT("USize")));
			const int32 Height = FCString::Atoi(*Read(TEXT("VSize")));
			T.Check(Width > 0 && Height > 0 && Width == FCString::Atoi(*Read(TEXT("UClamp")))
				&& Height == FCString::Atoi(*Read(TEXT("VClamp"))) && !Read(TEXT("Format")).IsEmpty(),
				TEXT("texture export supplies script dimensions and format without a renderer"));
		}
		if (!RT.FindPackageFile(TEXT("WeaponSounds")).IsEmpty())
		{
			FUSClass* Sound = Cls(TEXT("Engine.Sound"));
			FUSObject* Sample = RT.FindObject(TEXT("WeaponSounds.BaseGunTech.BShell1"), Sound);
			T.Check(Sample && Sample->Linker && Sample->Outer && Sample->Outer->Linker == Sample->Linker
				&& Sample->Outer->ExportIndex != INDEX_NONE && Sample->Outer->Outer == Sample->Linker->PackageObject
				&& Sample->Linker->GetExport(Sample->Outer->ExportIndex) == Sample->Outer,
				TEXT("loading a sound also links its exported package group"));
			FUSObject* Effect = RT.FindObject(TEXT("WeaponSounds.PZoomIn1.P1ZoomIn1"), Sound);
			FUSObject* Group = RT.FindObject(TEXT("WeaponSounds.AssaultRifle.AssaultRifleFire"), Sound);
			T.Check(Seconds(Sample) > 0.f && Seconds(Effect) > 0.f && Seconds(Group) > 0.f,
				TEXT("package sound, procedural sound and sound group durations without playback"));
			T.Check(Sample && LoadAs(TEXT("WeaponSounds.BShell1"), Sound) == Sample
				&& LoadAs(TEXT("WeaponSounds.BShell1"), Object) == Sample,
				TEXT("dynamic loading resolves a sound by leaf and base class"));
			T.Check(Group && LoadAs(TEXT("WeaponSounds.AssaultRifleFire"), Sound) == Group,
				TEXT("dynamic loading accepts SoundGroup through Sound"));
			FUSClass* Texture = Cls(TEXT("Engine.Texture"));
			T.Check(!LoadAs(TEXT("WeaponSounds.BaseGunTech.BShell1"), Texture)
				&& !LoadAs(TEXT("WeaponSounds.BaseGunTech"), Texture)
				&& Sample && Sample->Outer && Sample->Outer->IsA(TEXT("Package"))
				&& LoadAs(TEXT("WeaponSounds.BaseGunTech"), Object) == Sample->Outer,
				TEXT("a failed dynamic load preserves the asset and its package group"));
		}
	}

	// The HUD can normalize human-readable strings. Scripts must get the original
	// characters, including byte sequences that happen to be valid UTF-8.
	{
		const TCHAR Bytes[] = { TCHAR(0xc3), TCHAR(0xa9), TCHAR(0x1b), 0 };
		const TCHAR Wide[] = { TCHAR(0xfffd), TCHAR(0x3a9), 0 };
		FUE2BitWriter W;
		W.WriteBit(false);
		W.WriteString(Bytes);
		W.WriteString(Wide);
		W.WriteBit(true);
		FUE2BitReader R(W.GetData().GetData(), W.GetNumBits());
		R.ReadBit();
		FUE2NetValue Ansi, Unicode;
		Ansi.ReadText(R);
		Unicode.ReadText(R);
		T.Eq(TEXT("RPC retains ANSI code units"), Ansi.GetScriptText(), Bytes);
		T.Eq(TEXT("RPC retains Unicode code units"), Unicode.GetScriptText(), Wide);
		T.Check(R.ReadBit() && !R.IsError() && R.AtEnd(), TEXT("RPC string alignment"));
	}
	{
		FUSFunction Function;
		FUSProperty Items, Flag;
		Function.Children = &Items;
		Items.Next = &Flag;
		Items.Class = RT.GetIntrinsicClass(TEXT("ArrayProperty"));
		Flag.Class = RT.GetIntrinsicClass(TEXT("BoolProperty"));
		Items.PropertyFlags = Flag.PropertyFlags = USFlags::CPF_Parm;
		Items.Type = EUSType::Array;
		Flag.Type = EUSType::Bool;
		FUE2NetValue List, Boolean;
		List.Kind = FUE2NetValue::EKind::Array;
		Boolean.Kind = FUE2NetValue::EKind::Bool;
		Boolean.I = 1;
		for (int32 Size : { 0, 3 })
		{
			List.I = Size;
			FUE2BitWriter W;
			const FUE2WireContext Ctx;
			const bool bSent = UE2Codec::WriteFunctionParams(W, &Function, { List, Boolean }, Ctx);
			FUE2BitReader R(W.GetData().GetData(), W.GetNumBits());
			TArray<TPair<FName, FUE2NetValue>> Values;
			T.Check(bSent && W.GetNumBits() == 2 && (W.GetData()[0] & 1) == int32(Size != 0)
				&& UE2Codec::ReadFunctionParams(R, &Function, Values, Ctx) && R.AtEnd()
				&& Values.Num() == 2 && Values[1].Value.I == 1,
				Size ? TEXT("RPC nonempty dynamic array followed by bool") : TEXT("RPC empty dynamic array followed by bool"));
		}
	}

	{
		using namespace USToken;
		FUSStruct Node;
		Node.Script = { PrimitiveCast, 0x59, RotationConst };
		const int32 Axes[] = { -1, 65536, 65537 };
		Node.Script.Append(reinterpret_cast<const uint8*>(Axes), sizeof(Axes));
		FUSFrame Frame(nullptr, &Node, Node.Script.GetData(), nullptr);
		FString Result;
		Frame.Step(nullptr, &Result);
		T.Eq(TEXT("rotator string uses unsigned 16-bit axes"), Result, TEXT("65535,0,1"));
	}

	// An expression such as ReadRecord().Labels[1] needs the returned struct
	// after the function has gone out of scope. The reference table owns no fields.
	{
		using namespace USToken;
		static FUSStruct Record;
		static FUSProperty Labels, Returned, Argument;
		static FUSFunction Getter;
		Record.Flags = USF_Field;
		Record.PropertiesSize = 2 * sizeof(FString);
		Record.AllProps = Record.CtorProps = { &Labels };
		Labels.Outer = &Record;
		Labels.Type = EUSType::Str;
		Labels.ArrayDim = 2;
		Labels.ElementSize = sizeof(FString);
		Returned.Type = EUSType::Struct;
		Returned.Struct = &Record;
		Returned.ElementSize = Record.PropertiesSize;
		Argument.Type = EUSType::Str;
		Argument.ElementSize = sizeof(FString);
		Getter.Parms = { &Argument };
		Getter.ReturnProperty = &Returned;
		Getter.FunctionFlags = USFlags::FUNC_Native;
		Getter.Func = [](FUSObject*, FUSFrame& Stack, void* Result)
		{
			FString Text;
			Stack.Step(Stack.Object, &Text);
			++Stack.Code; // EndFunctionParms
			if (Result) static_cast<FString*>(Result)[1] = MoveTemp(Text);
		};
		FUSStruct Node;
		Node.Script = { ArrayElement, IntOne, StructMember, 0, 0, 0, 0, FinalFunction, 0, 0, 0, 0,
			LocalVariable, 0, 0, 0, 0, EndFunctionParms };
		const int32 FieldRef = RT.AddRefObject(&Labels), FuncRef = RT.AddRefObject(&Getter);
		const int32 ArgRef = RT.AddRefObject(&Argument);
		FMemory::Memcpy(Node.Script.GetData() + 3, &FieldRef, sizeof(FieldRef));
		FMemory::Memcpy(Node.Script.GetData() + 8, &FuncRef, sizeof(FuncRef));
		FMemory::Memcpy(Node.Script.GetData() + 13, &ArgRef, sizeof(ArgRef));
		FUSObject* Host = RT.ObjectClass()->GetDefaultObject();
		FString Arguments[] = { TEXT("element"), TEXT("unrelated") };
		FUSFrame Frame(Host, &Node, Node.Script.GetData(), reinterpret_cast<uint8*>(Arguments));
		FString Result = TEXT("previous");
		Frame.Step(Host, &Result);
		T.Check(!USVM::GAbort && !USVM::GPropAddr && Frame.CodeOffset() == Node.Script.Num()
			&& Result == TEXT("element"), TEXT("read a fixed string array from a temporary struct"));
		// Discarding the getter's result should leave the reusable statement
		// buffer untouched, even when the struct contains owned strings.
		FString Scratch[2];
		Frame.DiscardResult = Scratch;
		for (int32 I = 0; I < 4; ++I)
		{
			Frame.Code = Node.Script.GetData() + 7;
			Frame.Step(Host, Scratch);
		}
		T.Check(!USVM::GAbort && Scratch[1].IsEmpty() && Frame.CodeOffset() == Node.Script.Num(),
			TEXT("discarded struct returns use separate owned storage"));

		// The out argument aliases the second string in the returned instance.
		// Get(Record.Labels[1]).Labels[1] observes the write-back.
		static FUSFunction Update;
		static FUSProperty Target, Stored;
		Target.Type = EUSType::Str;
		Target.ElementSize = sizeof(FString);
		Target.PropertyFlags = USFlags::CPF_OutParm;
		Stored.Type = EUSType::Struct;
		Stored.Struct = &Record;
		Stored.ElementSize = Record.PropertiesSize;
		Update.Parms = Update.CtorProps = { &Target };
		Update.PropertiesSize = sizeof(FString);
		Update.ReturnProperty = &Returned;
		Update.Script = { Let, LocalVariable, 0, 0, 0, 0, StringConst, 'n', 'e', 'w', 0, Return, InstanceVariable, 0, 0, 0, 0 };
		const int32 TargetRef = RT.AddRefObject(&Target), StoredRef = RT.AddRefObject(&Stored), UpdateRef = RT.AddRefObject(&Update);
		FMemory::Memcpy(Update.Script.GetData() + 2, &TargetRef, sizeof(TargetRef));
		FMemory::Memcpy(Update.Script.GetData() + 13, &StoredRef, sizeof(StoredRef));
		Node.Script = { ArrayElement, IntOne, StructMember, 0, 0, 0, 0, FinalFunction, 0, 0, 0, 0,
			ArrayElement, IntOne, StructMember, 0, 0, 0, 0, InstanceVariable, 0, 0, 0, 0, EndFunctionParms };
		FMemory::Memcpy(Node.Script.GetData() + 3, &FieldRef, sizeof(FieldRef));
		FMemory::Memcpy(Node.Script.GetData() + 8, &UpdateRef, sizeof(UpdateRef));
		FMemory::Memcpy(Node.Script.GetData() + 15, &FieldRef, sizeof(FieldRef));
		FMemory::Memcpy(Node.Script.GetData() + 20, &StoredRef, sizeof(StoredRef));
		FUSClass Type;
		Type.PropertiesSize = Record.PropertiesSize;
		FUSObject Instance;
		Instance.Class = &Type;
		Instance.Data = reinterpret_cast<uint8*>(Arguments);
		FUSFrame Call(&Instance, &Node, Node.Script.GetData(), nullptr);
		Call.Step(&Instance, &Result);
		T.Check(!USVM::GAbort && Result == TEXT("new") && Arguments[1] == Result && Call.CodeOffset() == Node.Script.Num(),
			TEXT("array read from a returned instance observes out argument writes"));
		USVM::GProperty = nullptr;
		USVM::GPropAddr = nullptr;
	}

	// UE2 uses a case-insensitive FString comparison for a string switch,
	// even though the ordinary string == operator is case-sensitive.
	{
		using namespace USToken;
		static FUSStruct Node;
		Node.Name = TEXT("StringSwitchTest");
		Node.Script = {Switch, 0, StringConst, 'A', 0, Case, 12, 0, StringConst, 'a', 0, IntOne,
			Case, 0xff, 0xff, IntZero};
		FUSFrame Frame(nullptr, &Node, Node.Script.GetData(), nullptr);
		int32 Result = 0;
		Frame.Step(nullptr, &Result);
		T.Check(!USVM::GAbort && Frame.CodeOffset() == 11, TEXT("switch compares strings without case"));
	}

	// A None context on an iterator skips its call and loop without writing to the statement's result buffer.
	{
		using namespace USToken;
		FUSStruct Node;
		Node.Name = TEXT("NullIteratorTest");
		Node.Script = {Iterator, Context, NoObject, 2, 0, 0, FirstNative, EndFunctionParms,
			11, 0, IteratorNext, IteratorPop, IntOne};
		FUSFrame Frame(nullptr, &Node, Node.Script.GetData(), nullptr);
		int32 Result = 37;
		Frame.Step(nullptr, &Result);
		T.Check(!USVM::GAbort && Frame.CodeOffset() == 12 && Result == 37, TEXT("iterator.None skips loop"));
		Frame.Step(nullptr, &Result);
		T.Eq(TEXT("iterator.None resumes after pop"), Result, 1);

		// UCC can encode the None-context skip through the loop, including IteratorPop.
		Node.Script[3] = 6;
		Frame.Code = Node.Script.GetData();
		Result = 37;
		Frame.Step(nullptr, &Result);
		T.Check(!USVM::GAbort && Frame.CodeOffset() == 12 && Result == 37, TEXT("iterator.None skips compiled loop"));
	}

	// foreach AllObjects(class'Pawn', Owner) with no match, one match and a break.
	{
		using namespace USToken;
		FUSWorld World;
		FUSObject* Host = World.ConstructObject(Cls(TEXT("Engine.Actor")));
		FUSClass* Kind = Cls(TEXT("Engine.Pawn"));
		FUSPropRef Output;
		if (Host && Kind && Output.Resolve(Host->Class, TEXT("Owner")))
		{
			FUSStruct Node;
			Node.Script = { Iterator, 197, ObjectConst, 0, 0, 0, 0, InstanceVariable, 0, 0, 0, 0,
				EndFunctionParms, 16, 0, IteratorNext, IteratorPop, IntOne };
			const int32 ClassRef = RT.AddRefObject(Kind);
			const int32 PropRef = RT.AddRefObject(Output.Prop);
			FMemory::Memcpy(Node.Script.GetData() + 3, &ClassRef, sizeof(ClassRef));
			FMemory::Memcpy(Node.Script.GetData() + 8, &PropRef, sizeof(PropRef));
			auto RunLoop = [&](FUSObject* Expected)
			{
				Output.Set(Host, Host);
				FUSFrame Frame(Host, &Node, Node.Script.GetData(), nullptr);
				Frame.Step(Host, nullptr);
				return !USVM::GAbort && Frame.CodeOffset() == Node.Script[13] + 1 && Output.Get<FUSObject*>(Host) == Expected;
			};
			FUE2PackageHeader CoreHeader;
			const bool bRead = UE2ReadPackageHeader(RT.FindPackageFile(TEXT("Core")), CoreHeader);
			const bool bEarlyPreview = bRead && CoreHeader.Generations.Num() > 62 && CoreHeader.Generations.Num() < 68;
			T.Check(bRead && RunLoop(bEarlyPreview ? Host : nullptr), TEXT("AllObjects empty loop output"));
			FUSObject* Pawn = World.ConstructObject(Kind);
			T.Check(Pawn && RunLoop(bEarlyPreview ? Pawn : nullptr), TEXT("AllObjects exhausted loop output"));
			Node.Script[13] = 15;
			Node.Script[15] = IteratorPop;
			T.Check(Pawn && RunLoop(Pawn), TEXT("AllObjects break keeps the match"));
		}
		else
		{
			T.Check(false, TEXT("AllObjects test setup"));
		}
	}

	{
		FUSGameFiles Catalog;
		Catalog.MountInstall({ TEXT("Left/Main.u"), TEXT("Left/Pair.utx"), TEXT("Left/Pair.usx"),
			TEXT("Right/MAIN.u"), TEXT("Right/Main.u"), TEXT("Right/Main.u"), TEXT("System/Settings.ini") },
			{ { TEXT("main"), TEXT("Cache/System/Main.u") }, { TEXT("pair"), TEXT("Left/Pair.utx") } });
		Catalog.AddFile(TEXT("Left/Main.u"));
		Catalog.AddFile(TEXT("Extras/Additional.u"));
		const TArray<FString> Names = Catalog.Names({}, {});
		T.Check(Names.Num() == 7 && Names[0] == TEXT("Main") && Names[1] == TEXT("Pair") && Names[2] == TEXT("Pair")
			&& Names[3].Equals(TEXT("MAIN"), ESearchCase::CaseSensitive) && Names[4] == TEXT("Main")
			&& Names[5] == TEXT("Main") && Names[6] == TEXT("Additional")
			&& Catalog.Names(TEXT("u"), TEXT("ma")).Num() == 4,
			TEXT("package search preserves repeated matches and excludes unrelated files"));
		T.Check(Catalog.ByLeaf.FindRef(TEXT("main.u")) == TEXT("Cache/System/Main.u") && Catalog.ByLeaf.Num() == 4,
			TEXT("package lookup keeps the mounted copy and distinguishes extensions"));
	}
	{
		const TArray<FString> Scripts = RT.GetPackageNames(TEXT("U"), TEXT("coRe"));
		T.Check(Scripts.Contains(TEXT("Core")) && RT.GetPackageNames({}, {}).Contains(TEXT("Engine")),
			TEXT("package list returns bare names and accepts empty filters"));
		T.Check(RT.GetPackageNames(TEXT(".u"), TEXT("Core")).IsEmpty()
			&& RT.GetPackageNames(TEXT("u"), TEXT("Core*")).IsEmpty()
			&& RT.GetPackageNames({}, TEXT("../")).IsEmpty(), TEXT("package filters are literal"));
		if (FUSFunction* Files = Func(RT.ObjectClass(), TEXT("AllPackageFiles")))
		{
			using namespace USToken;
			FUSParms Args(Files);
			Args.Str(TEXT("initial"));
			FUSStruct Node;
			Node.Script = { LocalVariable, 0, 0, 0, 0, StringConst, 'U', 0, StringConst, 'c', 'O', 'r', 'E', 0,
				EndFunctionParms, 18, 0, IteratorNext, IteratorPop, IntOne };
			const int32 Ref = RT.AddRefObject(Args.ParmProp(0));
			FMemory::Memcpy(Node.Script.GetData() + 1, &Ref, sizeof(Ref));
			auto Iterate = [&]()
			{
				FUSObject* Host = RT.ObjectClass()->GetDefaultObject();
				FUSFrame Frame(Host, &Node, Node.Script.GetData(), Args.ParmAddr(0) - Args.ParmProp(0)->Offset);
				USVM::CallFunction(Host, Frame, nullptr, Files);
				return !USVM::GAbort && Frame.CodeOffset() == Node.Script[15] + 1;
			};
			T.Check(Iterate() && Args.GetStr(0).IsEmpty(), TEXT("AllPackageFiles clears the exhausted output"));
			Node.Script[15] = 17;
			Node.Script[17] = IteratorPop;
			T.Check(Iterate() && Scripts.Contains(Args.GetStr(0)), TEXT("AllPackageFiles break keeps the match"));
		}
	}

	{
		using namespace USToken;
		// Inferred context types are cached by bytecode address.
		static FUSStruct Node;
		Node.Name = TEXT("NullContextValueTest");
		Node.Script = {Context, NoObject, 1, 0, 4, IntOne};
		FUSFrame Frame(nullptr, &Node, Node.Script.GetData(), nullptr);
		int32 Result = 37;
		Frame.Step(nullptr, &Result);
		T.Check(!USVM::GAbort && Result == 0 && Frame.CodeOffset() == Node.Script.Num(),
			TEXT("context.None clears typed result"));

		FUSStruct Truncated;
		Truncated.Script = {IntConst, 0};
		const uint8* Code = Truncated.Script.GetData();
		const FUSExprType Type = USVM::InferExpr(&Truncated, Code, nullptr);
		T.Check(!Type.IsKnown() && Code == Truncated.Script.GetData() + Truncated.Script.Num(),
			TEXT("inference stops at truncated constant"));
	}

	// ---- layout of the core structs (natives rely on it) ----
	{
		FUSStruct* V = static_cast<FUSStruct*>(RT.FindObject(TEXT("Core.Object.Vector")));
		FUSStruct* R = static_cast<FUSStruct*>(RT.FindObject(TEXT("Core.Object.Rotator")));
		FUSStruct* Col = static_cast<FUSStruct*>(RT.FindObject(TEXT("Core.Object.Color")));
		T.Check(V && V->PropertiesSize == 12 && V->FindPropertyByName(TEXT("Y")) && V->FindPropertyByName(TEXT("Y"))->Offset == 4
			&& V->FindPropertyByName(TEXT("Z"))->Offset == 8, TEXT("layout.Vector"));
		T.Check(R && R->PropertiesSize == 12 && R->FindPropertyByName(TEXT("Yaw")) && R->FindPropertyByName(TEXT("Yaw"))->Offset == 4, TEXT("layout.Rotator"));
		T.Check(Col && Col->PropertiesSize == 4 && Col->FindPropertyByName(TEXT("R")) && Col->FindPropertyByName(TEXT("R"))->Offset == 2, TEXT("layout.Color"));
	}

	{
		FUSWorld Online;
		Online.bMakeNames = false;
		FUSClass* PoolClass = Cls(TEXT("Engine.ObjectPool"));
		FUSObject* First = Online.ConstructObject(PoolClass);
		FUSObject* Second = Online.ConstructObject(PoolClass);
		FUSObject* Named = Online.ConstructObject(PoolClass, nullptr, TEXT("FirstPool"));
		FUSObject* NamedChild = Online.ConstructObject(PoolClass, Named, TEXT("DataOne"));
		FUSObject* Child = Online.ConstructObject(PoolClass, First, TEXT("DataOne"));
		T.Check(First && Second && First != Second && First->Name == TEXT("ObjectPool") && First->Name == Second->Name
			&& Online.GetObjects().Contains(First) && Online.GetObjects().Contains(Second), TEXT("online objects retain independent identities"));
		auto FindPool = [&](FUSObject* Target) -> FUSObject*
		{
			if (!Target || !Named) return nullptr;
			FCall Lookup(TEXT("Core.Object"), TEXT("FindObject"));
			Lookup.P.Str(Target->GetPathName()).Object(PoolClass);
			Lookup.Go(Named);
			return Lookup.P.ReturnObject();
		};
		T.Check(NamedChild && NamedChild->GetPathName() == TEXT("Package.FirstPool.DataOne")
			&& FindPool(NamedChild) == NamedChild, TEXT("online explicit object path resolves"));
		T.Check(First && Child && !FindPool(First) && !FindPool(Child), TEXT("a transient name is not an object path"));
		FUSObject* A = Online.SpawnActor(Cls(TEXT("Engine.Info")), nullptr, NAME_None, nullptr, nullptr, nullptr);
		T.Check(A && A->Name == TEXT("Info"), TEXT("online actors use their class name"));
	}

	{
		// Stock ObjectPool.AllocateObject creates a new object with the pool's Outer.
		FUSWorld World;
		FUSClass* PoolClass = Cls(TEXT("Engine.ObjectPool"));
		FUSObject* Parent = World.ConstructObject(PoolClass);
		FUSObject* Pool = World.ConstructObject(PoolClass, Parent);
		FUSFunction* Allocate = Func(PoolClass, TEXT("AllocateObject"));
		auto AllocateFrom = [&](FUSObject* Source) -> FUSObject*
		{
			if (!Source || !Allocate)
			{
				return nullptr;
			}
			FUSParms Parms(Allocate);
			Parms.Object(PoolClass);
			Parms.Call(Source);
			return Parms.ReturnObject();
		};
		FUSObject* Child = AllocateFrom(Pool);
		T.Check(Child && Child->Outer == Parent, TEXT("ObjectPool preserves explicit Outer"));
		FUSObject* Loose = AllocateFrom(Parent);
		T.Check(Loose && Loose->Outer == RT.GetTransientPackage(), TEXT("new(None) uses transient package"));
		T.Check(Parent && Parent->GetPathName() == TEXT("Package.ObjectPool0"), TEXT("UE2 temporary object path"));
		World.ConstructObject(PoolClass, Parent, TEXT("ObjectPool4"));
		FUSObject* Sibling = World.ConstructObject(PoolClass, Parent);
		T.Check(Sibling && Sibling->Name == TEXT("ObjectPool5"), TEXT("UE2 generated names skip existing siblings"));
		if (Child && Loose)
		{
			// Keep one allocation via an array and leave another in an unreachable cycle.
			FUSFunction* Free = Func(PoolClass, TEXT("FreeObject"));
			FUSParms(Free).Object(Child).Call(Pool);
			FUSParms(Free).Object(Loose).Call(Loose);
			FUSObject* Host = World.ConstructObject(Cls(TEXT("Engine.Actor")));
			const int32 Before = World.GetObjects().Num();
			FCall Garbage(TEXT("Engine.Actor"), TEXT("ConsoleCommand"));
			Garbage.P.Str(TEXT("OBJ GARBAGE")).Skip();
			Garbage.Go(Host);
			T.Check(World.GetObjects().Num() == Before, TEXT("collection waits for the script call to finish"));
			World.CleanupDestroyed();
			T.Check(World.GetObjects().Num() == Before - 1 && !World.GetObjects().Contains(Loose)
				&& World.GetObjects().Contains(Child) && World.GetObjects().Contains(Sibling),
				TEXT("collection releases script cycles and retains array entries and native roots"));
		}
		if (Child && World.GetObjects().Contains(Child))
		{
			World.MarkPendingKill(Parent);
			World.CleanupDestroyed();
			FUSPropRef Outer;
			Outer.Resolve(PoolClass, TEXT("Outer"));
			T.Check(Outer.Prop && !Child->Outer && !Outer.Get<FUSObject*>(Child), TEXT("cleanup clears reflected Outer"));
			T.Check(AllocateFrom(Pool) == Child, TEXT("ObjectPool reuses the released object"));
			FUSParms(Func(PoolClass, TEXT("FreeObject"))).Object(Child).Call(Pool);
			FUSParms(Func(PoolClass, TEXT("Shrink"))).Call(Pool);
			World.RequestGarbageCollection();
			World.CleanupDestroyed();
			T.Check(!World.GetObjects().Contains(Child), TEXT("ObjectPool.Shrink releases the last reference"));
		}
	}

	{
		FUSWorld World;
		FUSClass* MasterClass = Cls(TEXT("Engine.InteractionMaster"));
		FUSObject* Master = World.ConstructObject(MasterClass);
		FUSObject* Viewport = World.ConstructObject(Cls(TEXT("Engine.Viewport")), World.ConstructObject(Cls(TEXT("Engine.Client"))));
		FUSPropRef Console;
		Console.Resolve(Viewport->Class, TEXT("Console"));
		FUSParms Add(Func(MasterClass, TEXT("AddInteraction")));
		Add.Str(TEXT("XInterface.ExtendedConsole")).Object(nullptr).Call(Master);
		FUSObject* First = Add.ReturnObject();
		World.RequestGarbageCollection();
		World.CleanupDestroyed();
		T.Check(First && World.GetObjects().Contains(First), TEXT("global interaction array owns the console"));
		if (Console.Prop && First && World.GetObjects().Contains(First))
		{
			Console.Set<FUSObject*>(Viewport, First);
			FUSParms(Func(MasterClass, TEXT("RemoveInteraction"))).Object(First).Call(Master);
			World.RequestGarbageCollection();
			World.CleanupDestroyed();
			T.Check(World.GetObjects().Contains(First), TEXT("viewport retains a detached console"));
			FUSParms Replacement(Func(MasterClass, TEXT("AddInteraction")));
			Replacement.Str(TEXT("XInterface.ExtendedConsole")).Object(nullptr).Call(Master);
			FUSObject* Second = Replacement.ReturnObject();
			Console.Set<FUSObject*>(Viewport, Second);
			World.RequestGarbageCollection();
			World.CleanupDestroyed();
			T.Check(Second && World.GetObjects().Contains(Second) && !World.GetObjects().Contains(First),
				TEXT("console replacement releases the obsolete interaction"));
		}
	}

	// ---- Core natives called directly (C++ -> native, NativeParm frames) ----
	{
		FCall Abs(TEXT("Core.Object"), TEXT("Abs"));
		Abs.P.Float(-3.5f);
		Abs.Go();
		T.Near(TEXT("native.Abs"), Abs.P.ReturnFloat(), 3.5f);

		if (Func(Abs.C, TEXT("RoundWithFractionalCarry")))
		{
			auto Step = [](float In, float& Fraction)
			{
				FCall C(TEXT("Core.Object"), TEXT("RoundWithFractionalCarry"));
				C.P.Float(In).Float(Fraction);
				C.Go();
				Fraction = C.P.GetFloat(1);
				return C.P.ReturnInt();
			};
			float Carry = 0.33f;
			T.Eq(TEXT("rotation adds the incoming fraction"), Step(0.4f, Carry), 1);
			T.Near(TEXT("rotation retains a negative fraction"), Carry, -0.27f);
			T.Eq(TEXT("rotation reuses the last fraction"), Step(-0.4f, Carry), -1);
			T.Near(TEXT("opposite rotation restores the fraction"), Carry, 0.33f);
			Carry = 0.f;
			T.Eq(TEXT("rotation rounds negative halves up"), Step(-1.5f, Carry), -1);
			T.Near(TEXT("rotation half-unit residual"), Carry, -0.5f);
		}

		FCall Mid(TEXT("Core.Object"), TEXT("Mid"));
		Mid.P.Str(TEXT("Unreal Tournament")).Int(7).Int(4);
		Mid.Go();
		T.Eq(TEXT("native.Mid"), Mid.P.ReturnStr(), TEXT("Tour"));
		FCall MissingDelimiter(TEXT("Core.Object"), TEXT("Mid"));
		MissingDelimiter.P.Str(TEXT("Stone")).Int(INDEX_NONE).Int(65535);
		MissingDelimiter.Go();
		T.Eq(TEXT("Mid from a failed search"), MissingDelimiter.P.ReturnStr(), TEXT(""));

		FCall CompareZero(TEXT("Core.Object"), TEXT("StrCmp"));
		CompareZero.P.Str(TEXT("abc")).Str(TEXT("def")).Int(0);
		CompareZero.Go();
		T.Eq(TEXT("StrCmp with an explicit length of zero"), CompareZero.P.ReturnInt(), 0);

		FCall InStr(TEXT("Core.Object"), TEXT("InStr"));
		InStr.P.Str(TEXT("DM-Rankin")).Str(TEXT("-"));
		InStr.Go();
		T.Eq(TEXT("native.InStr"), InStr.P.ReturnInt(), 2);

		FCall Divide(TEXT("Core.Object"), TEXT("Divide"));
		Divide.P.Str(TEXT("Key=Value")).Str(TEXT("="));
		Divide.Go();
		T.Check(Divide.P.ReturnBool() && Divide.P.GetStr(2) == TEXT("Key") && Divide.P.GetStr(3) == TEXT("Value"), TEXT("native.Divide(out)"),
			Divide.P.GetStr(2) + TEXT("|") + Divide.P.GetStr(3));

		FCall Repl(TEXT("Core.Object"), TEXT("Repl"));
		Repl.P.Str(TEXT("a.B.c")).Str(TEXT("b")).Str(TEXT("x"));
		Repl.Go();
		T.Eq(TEXT("native.Repl(case-insensitive)"), Repl.P.ReturnStr(), TEXT("a.x.c"));

		FCall VSize(TEXT("Core.Object"), TEXT("VSize"));
		VSize.P.Vector(FUSVector(3, 4, 12));
		VSize.Go();
		T.Near(TEXT("native.VSize"), VSize.P.ReturnFloat(), 13.f);
	}

	// ---- stock script functions (bytecode) ----
	{
		FCall C(TEXT("Core.Object"), TEXT("GetItemName"));
		C.P.Str(TEXT("XGame.xPawn"));
		C.Go();
		T.Eq(TEXT("Object.GetItemName"), C.P.ReturnStr(), TEXT("xPawn"));
	}
	{
		FCall C(TEXT("Core.Object"), TEXT("ReplaceText"));
		C.P.Str(TEXT("one-two-three")).Str(TEXT("-")).Str(TEXT(" + "));
		C.Go();
		T.Eq(TEXT("Object.ReplaceText(out)"), C.P.GetStr(0), TEXT("one + two + three"));
	}
	{
		// Compile the equivalent of class'Actor'.Outer.ReplaceText(Text, "_", "/").
		// Calling ProcessEvent directly would miss the script-to-script dispatch.
		using namespace USToken;
		FCall C(TEXT("Core.Object"), TEXT("ReplaceText"));
		C.P.Str(TEXT("One_two_three"));
		FUSObject* Package = RT.ActorClass ? RT.ActorClass->Outer : nullptr;
		if (C.Ok() && C.P.ParmProp(0) && Package)
		{
			FUSStruct Node;
			Node.Script = { LocalVariable, 0, 0, 0, 0, StringConst, '_', 0, StringConst, '/', 0, EndFunctionParms };
			const int32 Ref = RT.AddRefObject(C.P.ParmProp(0));
			FMemory::Memcpy(Node.Script.GetData() + 1, &Ref, sizeof(Ref));
			FUSFrame Caller(C.C->GetDefaultObject(), &Node, Node.Script.GetData(), C.P.ParmAddr(0) - C.P.ParmProp(0)->Offset);
			USVM::CallFunction(Package, Caller, nullptr, C.F);
		}
		T.Eq(TEXT("final static helper on package"), C.P.GetStr(0), TEXT("One/two/three"));
	}
	{
		for (const TCHAR* Name : { TEXT("Core.Package"), TEXT("Core.Class"), TEXT("Core.LinkerLoad") })
		{
			FUSClass* Type = Cls(Name);
			FUSObject* Defaults = Type ? Type->GetDefaultObject() : nullptr;
			FUSProperty* ClassProp = Defaults ? Defaults->FindProperty(TEXT("Class")) : nullptr;
			T.Check(Defaults && Defaults->Data && ClassProp && (Defaults->Flags & USF_ClassDefault)
				&& *reinterpret_cast<FUSObject**>(Defaults->Data + ClassProp->Offset) == Type,
				TEXT("native metadata class has its own default object"), Name);
		}
	}
	{
		FCall C(TEXT("Core.Object"), TEXT("RandRange"));
		C.P.Float(7.f).Float(7.f);
		C.Go();
		T.Near(TEXT("Object.RandRange"), C.P.ReturnFloat(), 7.f);
	}
	const TCHAR* Url = TEXT("?Game=XGame.xDeathMatch?Map=DM-Rankin?Mutator=XGame.MutInstaGib?NumBots=4");
	{
		FCall C(TEXT("Engine.GameInfo"), TEXT("ParseOption"));
		C.P.Str(Url).Str(TEXT("mutator"));
		C.Go();
		T.Eq(TEXT("GameInfo.ParseOption"), C.P.ReturnStr(), TEXT("XGame.MutInstaGib"));
	}
	{
		FCall C(TEXT("Engine.GameInfo"), TEXT("HasOption"));
		C.P.Str(Url).Str(TEXT("NumBots"));
		C.Go();
		const bool bHas = C.P.ReturnBool();
		FCall D(TEXT("Engine.GameInfo"), TEXT("HasOption"));
		D.P.Str(Url).Str(TEXT("Team"));
		D.Go();
		T.Check(bHas && !D.P.ReturnBool(), TEXT("GameInfo.HasOption"));
	}
	{
		FCall C(TEXT("Engine.GameInfo"), TEXT("GrabOption"));
		C.P.Str(TEXT("?Map=DM-Rankin?NumBots=4"));
		C.Go();
		T.Check(C.P.ReturnBool() && C.P.GetStr(1) == TEXT("Map=DM-Rankin") && C.P.GetStr(0) == TEXT("?NumBots=4"), TEXT("GameInfo.GrabOption(out,out)"),
			C.P.GetStr(0) + TEXT(" | ") + C.P.GetStr(1));
	}
	{
		FCall C(TEXT("Engine.GameInfo"), TEXT("GetKeyValue"));
		C.P.Str(TEXT("NumBots=4"));
		C.Go();
		T.Check(C.P.GetStr(1) == TEXT("NumBots") && C.P.GetStr(2) == TEXT("4"), TEXT("GameInfo.GetKeyValue"), C.P.GetStr(1) + TEXT("=") + C.P.GetStr(2));
	}
	{
		FCall C(TEXT("Engine.GameInfo"), TEXT("ParseKillMessage"));
		C.P.Str(TEXT("Alice")).Str(TEXT("Bob")).Str(TEXT("%o was fragged by %k"));
		C.Go();
		T.Eq(TEXT("GameInfo.ParseKillMessage"), C.P.ReturnStr(), TEXT("Bob was fragged by Alice"));
	}
	{
		FCall C(TEXT("Engine.StreamBase"), TEXT("RevInStr"));
		C.P.Str(TEXT("Music.Song.ogg")).Str(TEXT("."));
		C.Go();
		T.Eq(TEXT("StreamBase.RevInStr"), C.P.ReturnInt(), 10);
	}
	{
		FCall C(TEXT("Engine.LocalMessage"), TEXT("GetLifeTime"));
		C.P.Int(0);
		C.Go();
		T.Near(TEXT("LocalMessage.GetLifeTime(defaults)"), C.P.ReturnFloat(), 3.f);
	}
	{
		// localized default from XGame.int, read through the VM
		FUSLinker* XGame = RT.LoadPackage(TEXT("XGame"));
		int32 Next = RT.GetMetadata().Num();
		FUSObject* Referenced = XGame ? XGame->GetExport(XGame->FindClassExport(TEXT("MutInstaGib"))) : nullptr;
		const TSet<FName> Packages = { TEXT("XGame") };
		RT.FinishLoadingFields(Packages, Next);
		T.Check(Referenced && (Referenced->Flags & USF_Loaded) && !(Referenced->Flags & USF_LoadFailed)
			&& !(Referenced->ObjectFlags & (USFlags::RF_NeedLoad | USFlags::RF_NeedPostLoad))
			&& Next == RT.GetMetadata().Num(), TEXT("load completion resolves referenced class bodies and their fields"));
		const int32 End = Next;
		RT.FinishLoadingFields(Packages, Next);
		T.Eq(TEXT("a second load completion leaves the graph unchanged"), Next, End);
		FUSClass* C = Cls(TEXT("XGame.MutInstaGib"));
		FUSProperty* P = C ? C->FindPropertyByName(TEXT("FriendlyName")) : nullptr;
		FString Want;
		RT.GetLocalized(TEXT("XGame"), TEXT("MutInstaGib"), TEXT("FriendlyName"), Want);
		const FString Got = (P && C) ? *reinterpret_cast<const FString*>(C->Defaults.GetData() + P->Offset) : FString();
		T.Check(!Got.IsEmpty() && Got == Want, TEXT("localized MutInstaGib.FriendlyName"), Got);
		FUSClass* LG = Cls(TEXT("UnrealGame.MutLowGrav"));
		FUSProperty* G = LG ? LG->FindPropertyByName(TEXT("GravityZ")) : nullptr;
		const float Grav = G ? *reinterpret_cast<const float*>(LG->Defaults.GetData() + G->Offset) : 0.f;
		T.Check(Grav < 0.f, TEXT("defaults MutLowGrav.GravityZ"), FString::Printf(TEXT("%f"), Grav));
	}

	// ---- dynamic arrays on class defaults (XGame.TeamRedConfigured: FindCharIndex / AddCharacter / RemoveCharacter) ----
	{
		auto Find = [](const TCHAR* Name) { FCall C(TEXT("XGame.TeamRedConfigured"), TEXT("FindCharIndex")); C.P.Str(Name); C.Go(); return C.P.ReturnInt(); };
		const int32 Before = Find(TEXT("ScriptTestBot"));
		{
			FCall Add(TEXT("XGame.TeamRedConfigured"), TEXT("AddCharacter"));
			Add.P.Str(TEXT("ScriptTestBot"));
			Add.Go();
		}
		const int32 Added = Find(TEXT("ScriptTestBot"));
		{
			FCall Rem(TEXT("XGame.TeamRedConfigured"), TEXT("RemoveCharacter"));
			Rem.P.Int(Added).Int(1);
			Rem.Go();
		}
		const int32 After = Find(TEXT("ScriptTestBot"));
		T.Check(Before == -1 && Added >= 0 && After == -1, TEXT("dynarray add/find/remove"), FString::Printf(TEXT("%d %d %d"), Before, Added, After));
	}
	{
		FCall C(TEXT("Engine.StreamBase"), TEXT("ParseDirectories"));
		C.P.Str(TEXT("Music/Rock/Live/song.ogg"));
		C.Go();
		const FUSScriptArray* A = reinterpret_cast<const FUSScriptArray*>(C.P.ReturnAddr());
		FString Parts;
		for (int32 i = 0; A && i < A->Num; ++i)
		{
			Parts += reinterpret_cast<const FString*>(A->Data)[i] + TEXT("|");
		}
		T.Check(A && A->Num >= 3, TEXT("StreamBase.ParseDirectories(array return, insert)"), Parts);
	}
	{
		// switch on strings + localized text
		FCall C(TEXT("XGame.MutInstaGib"), TEXT("GetDescriptionText"));
		C.P.Str(TEXT("bAllowTranslocator"));
		C.Go();
		const FString Got = C.P.ReturnStr();
		T.Check(!Got.IsEmpty() && Got != TEXT("bAllowTranslocator"), TEXT("MutInstaGib.GetDescriptionText(switch)"), Got);
	}
	{
		int32 Total = 0;
		FString Lens;
		for (int32 Ladder = 0; Ladder < 6; ++Ladder)
		{
			FCall C(TEXT("XGame.UT2K4LadderInfo"), TEXT("LengthOfLadder"));
			C.P.Int(Ladder);
			C.Go();
			Lens += FString::Printf(TEXT("%d "), C.P.ReturnInt());
			Total += C.P.ReturnInt();
		}
		T.Check(Total > 10, TEXT("UT2K4LadderInfo.LengthOfLadder(switch, class context, dynamic arrays)"), Lens);
	}
	{
		FCall C(TEXT("XGame.UT2K4GameProfile"), TEXT("MoneyToString"));
		C.P.Int(1234567);
		C.Go();
		T.Check(C.P.ReturnStr().Contains(TEXT("234")), TEXT("UT2K4GameProfile.MoneyToString"), C.P.ReturnStr());
	}

	// Values cross-checked with a stock script using class'Engine.Actor' as an Object.
	{
		FUSClass* Actor = Cls(TEXT("Engine.Actor"));
		T.Check(Actor && Actor->IsA(TEXT("Field")) && Actor->Class->Outer && Actor->Class->Outer->IsA(TEXT("Package")),
			TEXT("class and package metadata inherit their native types"));
		auto TextOf = [](FUSObject* On, const TCHAR* Field)
		{
			FCall Query(TEXT("Core.Object"), TEXT("GetPropertyText"));
			Query.P.Str(Field);
			Query.Go(On);
			return Query.P.ReturnStr();
		};
		T.Eq(TEXT("class Name"), TextOf(Actor, TEXT("Name")), TEXT("Actor"));
		T.Eq(TEXT("class Class"), TextOf(Actor, TEXT("Class")), TEXT("Class'Core.Class'"));
		T.Eq(TEXT("class Outer"), TextOf(Actor, TEXT("Outer")), TEXT("Package'Engine'"));
		T.Check((Actor->Outer->ObjectFlags & USFlags::RF_Public) && !(Actor->Outer->ObjectFlags & USFlags::RF_Unreachable)
			&& TextOf(Actor->Outer, TEXT("ObjectFlags")) == FString::FromInt(int32(Actor->Outer->ObjectFlags)),
			TEXT("package retains public visibility and reports current flags after collection"));
		T.Check((Actor->ObjectFlags & USFlags::RF_Public) && !(Actor->ObjectFlags & USFlags::RF_NeedLoad)
			&& TextOf(Actor, TEXT("ObjectFlags")) == FString::FromInt(int32(Actor->ObjectFlags)), TEXT("loaded class object flags"));
		FUSWorld World;
		FUSObject* Created = World.ConstructObject(RT.ObjectClass(), nullptr, TEXT("TestFlags"), USFlags::RF_Public | USFlags::RF_Transient);
		T.Eq(TEXT("new object flags"), TextOf(Created, TEXT("ObjectFlags")), TEXT("16388"));
		FUSObject* System = World.ConstructObject(Cls(TEXT("Core.System")), nullptr, NAME_None, USFlags::RF_HasStack);
		T.Check(System && System->Name == TEXT("System1") && RT.HasMetadataName(System->Outer, TEXT("System0")),
			TEXT("automatic names avoid shared objects in the same package"));
		T.Check(System && !System->StateFrame && !(System->ObjectFlags & USFlags::RF_HasStack),
			TEXT("caller flags cannot create an execution stack"));
		FUSLinker* Loader = RT.LoadPackage(TEXT("Engine"));
		FUSClass* XPawn = Cls(TEXT("XGame.xPawn"));
		FUSObject* Params = RT.FindObject(TEXT("XGame.xPawn.PawnKParams"));
		T.Check(XPawn && Params && Params->Outer == XPawn, TEXT("class default subobject has its real outer"));
		T.Check(!RT.GetMetadata().ContainsByPredicate([XPawn](const FUSObject* O)
		{
			return XPawn && O && O->Outer == XPawn->Outer && O->Name == XPawn->Name && O->IsA(TEXT("Package"));
		}), TEXT("class default subobjects do not register duplicate package groups"));
		FUSObject* LaterChild = World.ConstructObject(RT.ObjectClass(), Actor->Outer);
		FCall NoRefs(TEXT("Core.Object"), TEXT("GetReferencers"));
		NoRefs.P.Object(nullptr).Skip();
		NoRefs.Go(Created);
		T.Check(!(Created->ObjectFlags & USFlags::RF_DebugSerialize), TEXT("GetReferencers(None) skips the reference walk"));
		FCall Refs(TEXT("Core.Object"), TEXT("GetReferencers"));
		Refs.P.Object(Actor->Outer).Skip();
		Refs.Go(Created);
		const FUSScriptArray* Array = reinterpret_cast<const FUSScriptArray*>(Refs.P.ParmAddr(1));
		int32 LoaderCount = 0;
		bool bLoaderBeforeChild = false;
		for (int32 I = 0; Array && Array->Data && I < Array->Num; ++I)
		{
			FUSObject* Ref = reinterpret_cast<FUSObject**>(Array->Data)[I];
			if (Ref == Loader) ++LoaderCount;
			if (Ref == LaterChild) bLoaderBeforeChild = LoaderCount == 1;
		}
		T.Check(LaterChild && bLoaderBeforeChild, TEXT("GetReferencers preserves metadata and instance registration order"));
		T.Check((Created->ObjectFlags & USFlags::RF_DebugSerialize) && (LaterChild->ObjectFlags & USFlags::RF_DebugSerialize)
			&& TextOf(Created, TEXT("ObjectFlags")) == FString::FromInt(int32(Created->ObjectFlags)),
			TEXT("GetReferencers serializes matching and nonmatching instances"));
		T.Check(Loader && Loader->IsA(TEXT("Linker")) && Loader->Class == Cls(TEXT("Core.LinkerLoad"))
			&& LoaderCount == 1, TEXT("GetReferencers includes the actual package loader once"));
		auto ReferencesOnce = [Created, &RT](FUSObject* Source, FUSObject* Target)
		{
			if (!Source || !Target) return false;
			const int32 Before = RT.GetMetadata().Num();
			FCall FindRefs(TEXT("Core.Object"), TEXT("GetReferencers"));
			FindRefs.P.Object(Target).Skip();
			FindRefs.Go(Created);
			const auto* Found = reinterpret_cast<const FUSScriptArray*>(FindRefs.P.ParmAddr(1));
			int32 Count = 0;
			for (int32 I = 0; Found && Found->Data && I < Found->Num; ++I)
			{
				if (reinterpret_cast<FUSObject**>(Found->Data)[I] == Source) ++Count;
			}
			return Count == 1 && Before == RT.GetMetadata().Num();
		};
		T.Check(ReferencesOnce(Cls(TEXT("Engine.Pawn"))->FindPropertyByName(TEXT("Controller")), Cls(TEXT("Engine.Controller"))),
			TEXT("GetReferencers visits the declared class of an object property"));
		T.Check(ReferencesOnce(Actor->FindFunction(TEXT("DisplayDebug")), Actor->FindPropertyByName(TEXT("CollisionRadius"))),
			TEXT("GetReferencers visits unexecuted script operands without loading more metadata"));
		T.Check(ReferencesOnce(Actor, Loader) && ReferencesOnce(Actor->FindPropertyByName(TEXT("Owner")), Loader),
			TEXT("class and property exports both reference their package loader"));
		T.Eq(TEXT("default Class"), TextOf(Actor->GetDefaultObject(), TEXT("Class")), TEXT("Class'Engine.Actor'"));
		FCall Setter(TEXT("Core.Object"), TEXT("SetPropertyText"));
		Setter.P.Str(TEXT("Name")).Str(TEXT("Unexpected"));
		Setter.Go(Actor->GetDefaultObject());
		T.Check(!Setter.P.ReturnBool(), TEXT("const identity cannot be changed through property text"));
		auto LookupClass = [&](const TCHAR* Native, const TCHAR* Path) -> FUSObject*
		{
			FCall Lookup(TEXT("Core.Object"), Native);
			Lookup.P.Str(Path).Object(Actor->Class);
			if (Lookup.F && Lookup.F->Parms.Num() > 2) Lookup.P.Bool(true);
			Lookup.Go(Created);
			return Lookup.P.ReturnObject();
		};
		TArray<FString> Settings;
		if (RT.GetConfigValue(TEXT("Engine.Engine"), TEXT("Console"), Settings, FUSRuntime::EConfigSource::System)
			&& !Settings.IsEmpty() && !Settings[0].IsEmpty())
		{
			FUSObject* Console = RT.FindClass(Settings[0]);
			T.Check(Console && LookupClass(TEXT("FindObject"), TEXT("ini:Engine.Engine.Console")) == Console
				&& LookupClass(TEXT("DynamicLoadObject"), TEXT("INI:Engine.Engine.Console")) == Console,
				TEXT("FindObject and DynamicLoadObject resolve configured console class"));
		}
		T.Check(!LookupClass(TEXT("FindObject"), TEXT("ini:"))
			&& !LookupClass(TEXT("DynamicLoadObject"), TEXT("ini:Engine.Engine.UnknownTestKey"))
			&& !LookupClass(TEXT("DynamicLoadObject"), TEXT("Actor")),
			TEXT("invalid config references and unqualified dynamic class loads fail"));
	}

	// Pawn.IsLocallyControlled casts Player to the native Viewport class imported by Engine.u.
	{
		struct FTestWorld : FUSWorld
		{
			FClientLevel Travel;
			virtual const FClientLevel* GetClientLevel() const override { return &Travel; }
		} World;
		USProps().Resolve();
		FUSClass* PlayerClass = Cls(TEXT("Engine.Player"));
		FUSClass* ViewportClass = Cls(TEXT("Engine.Viewport"));
		FUSClass* ClientClass = Cls(TEXT("Engine.Client"));
		FUSClass* PCClass = Cls(TEXT("Engine.PlayerController"));
		FUSObject* Client = World.ConstructObject(ClientClass);
		FUSObject* Viewport = World.ConstructObject(ViewportClass, Client);
		FUSObject* PC = World.ConstructObject(PCClass);
		FUSObject* Pawn = World.ConstructObject(Cls(TEXT("Engine.Pawn")));
		FUSObject* Level = World.ConstructObject(Cls(TEXT("Engine.LevelInfo")));
		FCall State(TEXT("Core.Object"), TEXT("GetStateName"));
		auto StateOf = [&State](FUSObject* O)
		{
			State.Go(O);
			return State.P.ReturnAddr() ? *reinterpret_cast<FName*>(State.P.ReturnAddr()) : FName(NAME_None);
		};
		T.Check(Level && StateOf(Level) == TEXT("LevelInfo") && (Level->ObjectFlags & USFlags::RF_HasStack),
			TEXT("level starts with an execution stack"));
		FCall InState(TEXT("Core.Object"), TEXT("IsInState"));
		InState.P.Name(TEXT("Actor"));
		InState.Go(Level);
		T.Check(InState.P.ReturnBool(), TEXT("IsInState follows the class chain"));
		T.Check(StateOf(Client).IsNone() && StateOf(PCClass).IsNone() && StateOf(PCClass->Outer).IsNone(),
			TEXT("ordinary objects and metadata have no state"));
		FUSObject* Interaction = World.ConstructObject(Cls(TEXT("Engine.Interaction")));
		const bool bBeforeInit = Interaction && StateOf(Interaction).IsNone();
		FCall Initialize(TEXT("Engine.Interaction"), TEXT("Initialize"));
		Initialize.Go(Interaction);
		T.Check(bBeforeInit && StateOf(Interaction) == TEXT("Interaction") && (Interaction->ObjectFlags & USFlags::RF_HasStack),
			TEXT("interaction starts execution at Initialize"));
		World.Travel.Map = TEXT("DM-Test");
		World.Travel.Host = TEXT("test.invalid");
		World.Travel.Port = 7787;
		World.Travel.RemoteAddress = TEXT("192.0.2.1:7787");
		World.Travel.Entry = World.ConstructObject(Cls(TEXT("Engine.LevelInfo")), RT.GetPackageObject(TEXT("Entry")));
		FCall Entry(TEXT("Engine.PlayerController"), TEXT("GetEntryLevel"));
		Entry.Go(PC);
		T.Check(Entry.P.ReturnObject() == World.Travel.Entry && Entry.P.ReturnObject() != Level, TEXT("separate client entry level"));
		FUSObject* Volume = World.ConstructObject(Cls(TEXT("Engine.DefaultPhysicsVolume")));
		FUSObject* EntryVolume = World.ConstructObject(Cls(TEXT("Engine.DefaultPhysicsVolume")));
		USProps().SetInitialVolume(Level, Volume);
		USProps().SetInitialVolume(World.Travel.Entry, EntryVolume);
		USProps().SetInitialVolume(Pawn, Volume);
		FCall AtPoint(TEXT("Engine.LevelInfo"), TEXT("GetPhysicsVolume"));
		AtPoint.P.Vector(FUSVector(1, 2, 3));
		AtPoint.Go(Level);
		T.Check(Volume && AtPoint.P.ReturnObject() == Volume && USProps().HeadVolume.Get<FUSObject*>(Pawn) == Volume,
			TEXT("the controller and its pawn can query the client level's default volume"));
		AtPoint.Go(World.Travel.Entry);
		T.Check(EntryVolume && AtPoint.P.ReturnObject() == EntryVolume && EntryVolume != Volume,
			TEXT("the entry level keeps its own physics volume"));
		FCall Endpoint(TEXT("Engine.PlayerController"), TEXT("GetServerNetworkAddress"));
		Endpoint.Go(PC);
		T.Eq(TEXT("resolved server endpoint"), Endpoint.P.ReturnStr(), World.Travel.RemoteAddress);
		FCall URL(TEXT("Engine.LevelInfo"), TEXT("GetLocalURL"));
		URL.Go(Level);
		T.Eq(TEXT("public travel URL"), URL.P.ReturnStr(), TEXT("test.invalid:7787/DM-Test"));
		FCall Lookup(TEXT("Core.Object"), TEXT("FindObject"));
		Lookup.P.Str(Viewport->GetPathName()).Object(PlayerClass);
		Lookup.Go(PC);
		T.Check(Lookup.P.ReturnObject() == Viewport, TEXT("FindObject resolves a live subclass instance"));
		FCall AnyClass(TEXT("Core.Object"), TEXT("FindObject"));
		AnyClass.P.Str(Viewport->GetPathName()).Object(nullptr);
		AnyClass.Go(PC);
		T.Check(AnyClass.P.ReturnObject() == Viewport, TEXT("FindObject with no class filter"));
		FUSFrame Caller(PC, nullptr, nullptr, nullptr);
		FUSFrame StaticFrame(PCClass->GetDefaultObject(), nullptr, nullptr, nullptr, &Caller);
		T.Check(&FUSWorld::ForCall(PCClass->GetDefaultObject(), StaticFrame) == &World,
			TEXT("static helper sees the calling instance's world"));
		TArray<FString> Bindings;
		UE2NetModMenus::GetInputBindings(nullptr, Bindings);
		T.Check(Bindings.Num() == 255 && !Bindings.ContainsByPredicate([](const FString& S) { return !S.IsEmpty(); }),
			TEXT("no player has no active key bindings"));
		T.Check(Viewport && Viewport->IsA(PlayerClass) && Viewport->FindProperty(TEXT("LocalInteractions"))
			&& ViewportClass->ClassWithin == ClientClass && RT.FindObject(TEXT("Engine.Viewport")) == ViewportClass,
			TEXT("native Viewport inherits Player within Client"));
		World.BindLocalViewport(Viewport, nullptr);
		FUSObject* Device = World.GetInputDevice();
		FUSProperty* Mouse = Device ? Device->FindProperty(TEXT("LeftMouse")) : nullptr;
		FUSProperty* Aliases = Device ? Device->FindProperty(TEXT("Aliases")) : nullptr;
		T.Check(Device && Device->IsA(TEXT("Subsystem")) && Device->Class->GetPathName() == TEXT("Engine.Input")
			&& RT.BindingProperties.Num() == 255 && Mouse && Mouse == RT.BindingProperties[1] && (Mouse->PropertyFlags & USFlags::CPF_Const)
			&& Aliases && Aliases->ArrayDim == 40 && Aliases->Struct && Aliases->Struct->FindPropertyByName(TEXT("Command")),
			TEXT("the live input device exposes its key fields and alias layout"));
		auto HasNativeRef = [&World](FUSObject* Source, FUSObject* Target)
		{
			bool bFound = false;
			World.VisitNativeReferences(Source, [&](FUSObject* Ref) { bFound |= Ref == Target; });
			return bFound && Target;
		};
		T.Check(HasNativeRef(Client, Viewport) && HasNativeRef(Viewport, Device) && HasNativeRef(Device, RT.InputKeys),
			TEXT("native client, viewport, input and key enum retain their live references"));
		if (Device && Mouse)
		{
			World.RefreshInputBindings();
			FString& Value = *reinterpret_cast<FString*>(Device->Data + Mouse->Offset);
			Value = TEXT("previous command");
			World.InvalidateInputBindings();
			World.RefreshInputBindings();
			T.Check(Value.IsEmpty(), TEXT("a same-frame binding change refreshes the local input snapshot"));
		}
		if (Device && Aliases && Aliases->Struct)
		{
			FUSProperty* Name = Aliases->Struct->FindPropertyByName(TEXT("Alias"));
			FUSProperty* Command = Aliases->Struct->FindPropertyByName(TEXT("Command"));
			if (Name && Command)
			{
				uint8* Row = Device->Data + Aliases->Offset + Aliases->ElementSize;
				*reinterpret_cast<FName*>(Row + Name->Offset) = TEXT("Fixture");
				*reinterpret_cast<FString*>(Row + Command->Offset) = TEXT("Jump");
			}
			FCall ReadAliases(TEXT("Engine.Security"), TEXT("LocalPerform"));
			ReadAliases.P.Int(100).Str(TEXT("")).Str(TEXT(""));
			ReadAliases.Go(World.ConstructObject(Cls(TEXT("Engine.Security"))));
			const FUSScriptArray* Rows = reinterpret_cast<const FUSScriptArray*>(ReadAliases.P.ParmAddr(3));
			T.Check(Rows && Rows->Num == Aliases->ArrayDim && Rows->Num > 1 && Rows->Data
				&& reinterpret_cast<const FString*>(Rows->Data)[1] == TEXT("Fixture = [Jump]"),
				TEXT("the alias query reads the active device's slot contents"));
		}
		auto KeyQuery = [PC](const TCHAR* S)
		{
			FCall Cmd(TEXT("Engine.PlayerController"), TEXT("ConsoleCommand"));
			Cmd.P.Str(S);
			Cmd.Go(PC);
			return Cmd.P.ReturnStr();
		};
		FUSPropRef Player;
		Player.Resolve(PCClass, TEXT("Player"));
		T.Check(KeyQuery(TEXT("KEYNAME 1")).IsEmpty(), TEXT("a controller without a player does not execute a viewport command"));
		Player.Set<FUSObject*>(PC, Viewport);
		T.Check(KeyQuery(TEXT("KEYNAME 1")) == TEXT("LeftMouse") && KeyQuery(TEXT("keynumber w")) == TEXT("87")
			&& KeyQuery(TEXT("KEYNAME 255")).IsEmpty() && KeyQuery(TEXT("KEYNUMBER NotARealKey")).IsEmpty(),
			TEXT("input query commands use the installed EInputKey values"));
		T.Check(KeyQuery(TEXT("KEYBINDING W")).IsEmpty() && KeyQuery(TEXT("COUNTBINDINGTOKEY MoveForward")) == TEXT("0")
			&& KeyQuery(TEXT("BINDINGTOKEY MoveForward")).IsEmpty() && KeyQuery(TEXT("FINDKEYBINDS Move")).IsEmpty(),
			TEXT("an unattached input device has no active bindings"));
		USProps().Level.Set<FUSObject*>(Pawn, Level);
		USProps().NetMode.Set<uint8>(Level, 3);
		USProps().PawnController.Set<FUSObject*>(Pawn, PC);
		FCall Local(TEXT("Engine.Pawn"), TEXT("IsLocallyControlled"));
		Player.Set<FUSObject*>(PC, World.ConstructObject(PlayerClass));
		Local.Go(Pawn);
		T.Check(Local.Ok() && !Local.P.ReturnBool(), TEXT("plain Player is remote"));
		USProps().Owner.Set<FUSObject*>(Pawn, PC);
		USProps().UpdateNetOwner(Pawn);
		T.Check(!USProps().bNetOwner.Get<uint32>(Pawn), TEXT("remote controller does not own a client proxy"));
		Player.Set<FUSObject*>(PC, Viewport);
		Local.Go(Pawn);
		T.Check(Local.Ok() && Local.P.ReturnBool(), TEXT("Viewport player is local"));
		USProps().UpdateNetOwner(Pawn);
		T.Check(USProps().bNetOwner.Get<uint32>(Pawn), TEXT("client owner chain reaches the viewport"));
		USProps().Owner.Set<FUSObject*>(Pawn, nullptr);
		USProps().UpdateNetOwner(Pawn);
		T.Check(!USProps().bNetOwner.Get<uint32>(Pawn), TEXT("lost owner clears ownership on the next bunch"));
		FUSObject* Vote = World.ConstructObject(Cls(TEXT("xVoting.VotingReplicationInfo")));
		FUSPropRef VoteField;
		VoteField.Resolve(PCClass, TEXT("VoteReplicationInfo"));
		USProps().SetActorOwner(Vote, PC);
		T.Check(Vote && VoteField.Get<FUSObject*>(PC) == Vote, TEXT("controller receives GainedChild on owner assignment"));
		USProps().SetActorOwner(Vote, nullptr);
		T.Check(VoteField.Prop && !VoteField.Get<FUSObject*>(PC), TEXT("controller receives LostChild on owner change"));

		// The server connection exists even when no Owner object is available on this client.
		FUSFunction* Ready = USVM::FindFunction(PC, TEXT("ServerShortTimeout"));
		FUSFunction* OnClient = USVM::FindFunction(PC, TEXT("ClientSetHUD"));
		USProps().Role.Set<uint8>(PC, 3);
		T.Check(USVM::EvalNetCondition(PC, Ready) && !USVM::EvalNetCondition(PC, OnClient),
			TEXT("controller replication on a client proxy"));
		USProps().Role.Set<uint8>(PC, 4);
		T.Check(!USVM::EvalNetCondition(PC, Ready) && USVM::EvalNetCondition(PC, OnClient),
			TEXT("controller replication on the authority"));
	}

	{
		// A later patch can extend a package without changing its GUID. HAVE
		// and the object table must be using the active runtime's generation.
		FUE2PackageHeader H;
		const FString EngineFile = RT.FindPackageFile(TEXT("Engine"));
		if (UE2ReadPackageHeader(EngineFile, H))
		{
			FUE2PackageMap Map;
			const int32 Common = FMath::Max(1, H.Generations.Num() - 1);
			Map.AddUses(FString::Printf(TEXT("GUID=%s PKG=Engine FLAGS=0 SIZE=0 GEN=%d"), *UE2GuidToString(H.Guid), Common));
			Map.MatchLocalPackages();
			const FUE2PackageInfo& Info = Map.GetList()[0];
			T.Check(Info.bGuidMatch && Info.LocalGeneration == H.Generations.Num()
				&& FPaths::IsSamePath(Info.LocalPath, EngineFile), TEXT("package map uses the mounted script generation"));
			T.Check(Map.GetVerifiedLinker(0) == RT.LoadPackage(TEXT("Engine")) && Info.ObjectCount == H.Generations[Common-1].Key
				&& Info.NameCount == H.Generations[Common-1].Value, TEXT("shared export and name ranges use the common generation"));
			FUSLinker* Engine = RT.LoadPackage(TEXT("Engine"));
			auto References = [&Map](FUSObject* Target)
			{
				int32 Count = 0;
				Map.VisitScriptReferences([&](FUSObject* O) { Count += O == Target; });
				return Count;
			};
			T.Check(Engine && References(Engine) == 1 && References(Engine->PackageObject) == 1,
				TEXT("live package map references its verified package and linker"));
			Map.MatchLocalPackages();
			T.Check(Engine && !References(Engine) && !References(Engine->PackageObject),
				TEXT("package rematch invalidates old native references"));
			Map.GetVerifiedLinker(0);
			Map.RemovePackages({ TEXT("Engine") });
			T.Check(Engine && !References(Engine) && !References(Engine->PackageObject),
				TEXT("removed packages no longer reported by the package map"));
		}
		else T.Check(false, TEXT("read active Engine header"));
		FUSClass* MapClass = Cls(TEXT("Engine.PackageMapLevel"));
		T.Check(MapClass && MapClass->IsChildOf(Cls(TEXT("Core.PackageMap"))), TEXT("level network package map class"));
		FUSClass* FontClass = Cls(TEXT("Engine.Font"));
		FUSClass* MeshClass = Cls(TEXT("Engine.SkeletalMesh"));
		T.Check(FontClass && FontClass->GetPackageName() == TEXT("Engine") && !RT.FindClass(TEXT("Core.Font")),
			TEXT("native font imports belong to Engine"));
		T.Check(MeshClass && MeshClass->IsChildOf(Cls(TEXT("Engine.Mesh"))) && MeshClass->IsChildOf(Cls(TEXT("Engine.Primitive")))
			&& !RT.FindClass(TEXT("Core.Mesh")), TEXT("native mesh class hierarchy and package"));
		if (!RT.FindPackageFile(TEXT("IpDrv")).IsEmpty())
		{
			FUSClass* Driver = Cls(TEXT("IpDrv.TcpNetDriver"));
			FUSClass* Connection = Cls(TEXT("IpDrv.TcpipConnection"));
			T.Check(Driver && Driver->IsChildOf(Cls(TEXT("Engine.NetDriver"))) && Driver->IsChildOf(Cls(TEXT("Core.Subsystem")))
				&& Connection && Connection->IsChildOf(Cls(TEXT("Engine.NetConnection"))) && Connection->IsChildOf(Cls(TEXT("Engine.Player"))),
				TEXT("network transport and connection have their UE2 base classes"));
		}
	}

	{
		FUE2NetConnection Connection;
		const FString MessageClass = TEXT("AntiTCC_2026r4.AntiTCCClientScreenMessage");
		Connection.RememberScreenMessage(TEXT("Other player"), MessageClass, 4, 7, 5);
		Connection.RememberScreenMessage(TEXT("No subject"), MessageClass, 4, 0, 0);
		Connection.RememberScreenMessage(TEXT("Another mod"), TEXT("Example.ClientScreenMessage"), 4, 5, 5);
		T.Check(Connection.GetAdmissionNotice().IsEmpty(), TEXT("unrelated notices cannot report a local admission failure"));
		Connection.RememberScreenMessage(TEXT("Local message"), MessageClass, 4, 5, 5);
		Connection.RememberScreenMessage(TEXT("Other player"), MessageClass, 1, 7, 5);
		T.Check(Connection.GetAdmissionNotice() == TEXT("Local message") && Connection.LastScreenMessage == TEXT("Local message"),
			TEXT("a broadcast about someone else preserves our localized notice and disconnect reason"));
		Connection.RememberScreenMessage(TEXT("Updated"), MessageClass, 1, 5, 5);
		T.Check(Connection.GetAdmissionNotice().IsEmpty(), TEXT("a newer local status replaces the previous notice"));
	}

	// A UE2 bunch can mix fields and calls. Each call sees only the preceding
	// properties, including when a later field overwrites the same property.
	{
		FUSProperty Serial;
		Serial.Class = RT.GetIntrinsicClass(TEXT("ByteProperty"));
		Serial.Name = TEXT("Serial");
		Serial.Type = EUSType::Byte;
		FUSFunction Sample;
		Sample.Class = RT.GetIntrinsicClass(TEXT("Function"));
		Sample.Name = TEXT("ClientSample");
		FUE2ClassNetCache Cache;
		Cache.Fields = { &Serial, &Sample };
		FUE2NetConnection Connection;
		Connection.State = FUE2NetConnection::EState::Joined;
		FUE2NetActor& Actor = Connection.Actors.Add(1);
		Actor.Channel = 1;
		Actor.NetCache = &Cache;
		TArray<int32> Events;
		int32 FirstBlocks = 0;
		Connection.OnActorUpdated = [&](const FUE2NetActor& A, const TArray<FString>& Changed)
		{
			if (A.bFirstFieldBlock) ++FirstBlocks;
			Events.Add(Changed.IsEmpty() ? 0 : A.Properties.FindRef(TEXT("Serial")).I);
		};
		Connection.OnFunctionCall = [&](const FUE2NetActor& A, FUSFunction*, const TArray<TPair<FName, FUE2NetValue>>&)
		{
			Events.Add(-A.Properties.FindRef(TEXT("Serial")).I);
		};
		FUE2BitWriter Bits;
		auto WriteSerial = [&](uint8 N) { Bits.WriteInt(0, 2); Bits.WriteByte(N); };
		WriteSerial(71);
		Bits.WriteInt(1, 2);
		Bits.WriteInt(1, 2);
		WriteSerial(72);
		Bits.WriteInt(1, 2);
		WriteSerial(73);
		FUE2NetConnection::FInBunch Bunch;
		Bunch.Channel = Actor.Channel;
		Bunch.Data = FUE2BitReader(Bits.GetData().GetData(), Bits.GetNumBits());
		Connection.ReceivedActorBunch(Bunch);
		const TArray<int32> Expected = { 71, -71, 0, -71, 72, -72, 73 };
		T.Check(Events == Expected && FirstBlocks == 1 && Connection.BunchErrors == 0 && Connection.FunctionsReceived == 3
			&& Connection.PropertiesReceived == 3, TEXT("actor bunch dispatches updates and calls in wire order"));
		Connection.State = FUE2NetConnection::EState::Idle;
	}

	// Exercise the initial actor bunch without a socket. A controller can
	// reference a map actor before that actor's own channel becomes relevant.
	{
		FUE2NetConnection Connection;
		Connection.State = FUE2NetConnection::EState::Joined;
		FUE2ObjectRef Placed, HudType, ScoreType;
		FUE2PackageHeader Header;
		const FString MapName = TEXT("DM-Rankin");
		if (UE2ReadPackageHeader(RT.FindPackageFile(MapName), Header))
		{
			Connection.MapName = MapName;
			FUE2PackageMap& Packages = Connection.GetPackageMap();
			Packages.AddUses(FString::Printf(TEXT("GUID=%s PKG=%s FLAGS=0 SIZE=0 GEN=%d"), *UE2GuidToString(Header.Guid),
				*MapName, Header.Generations.Num()));
			FUE2PackageHeader UiHeader;
			if (UE2ReadPackageHeader(RT.FindPackageFile(TEXT("XInterface")), UiHeader))
			{
				Packages.AddUses(FString::Printf(TEXT("GUID=%s PKG=XInterface FLAGS=0 SIZE=0 GEN=%d"),
					*UE2GuidToString(UiHeader.Guid), UiHeader.Generations.Num()));
			}
			Packages.MatchLocalPackages();
			Packages.Compute();
			Packages.FindObjectByPath(MapName + TEXT(".Mover0"), Placed);
			Packages.FindObjectByPath(TEXT("XInterface.HudCDeathmatch"), HudType);
			Packages.FindObjectByPath(TEXT("XInterface.ScoreBoardDeathMatch"), ScoreType);
		}
		FUE2NetScriptHUD HUD(Connection, nullptr);
		Connection.OnInitialBunchComplete = [&HUD](const FUE2NetActor& A) { HUD.InitialBunchComplete(A); };
		FUE2NetActor& Controller = Connection.Actors.Add(1);
		Controller.Channel = 1;
		Controller.Class = Cls(TEXT("Engine.PlayerController"));
		Controller.bInitialFields = true;
		Controller.bFirstFieldBlock = true;
		FUE2NetValue& Role = Controller.Properties.Add(TEXT("Role"));
		Role.Kind = FUE2NetValue::EKind::Byte;
		Role.I = 3; // ROLE_AutonomousProxy
		if (Placed.IsStatic())
		{
			FUE2NetValue& Target = Controller.Properties.Add(TEXT("ViewTarget"));
			Target.Kind = FUE2NetValue::EKind::Object;
			Target.Obj = Placed;
		}
		HUD.ActorOpened(Controller);
		Controller.bFirstFieldBlock = false;
		if (HudType.IsStatic() && ScoreType.IsStatic())
		{
			FUE2NetValue NewHud, NewScore;
			NewHud.Kind = NewScore.Kind = FUE2NetValue::EKind::Object;
			NewHud.Obj = HudType;
			NewScore.Obj = ScoreType;
			HUD.FunctionCall(Controller, Controller.Class->FindFunction(TEXT("ClientSetHUD")),
				{ { FName(TEXT("newHUDClass")), NewHud }, { FName(TEXT("newScoringClass")), NewScore } });
			T.Check(HUD.DescribePCProperty(TEXT("myHUD")).Contains(TEXT("HudCDeathmatch"))
				&& HUD.DescribePCProperty(TEXT("myHUD.ScoreBoard")).Contains(TEXT("ScoreBoardDeathMatch")),
				TEXT("the server-selected stock HUD and scoreboard are available to scripts with native drawing"));
		}
		T.Check(HUD.DescribePCProperty(TEXT("Player")) == TEXT("None") && HUD.DescribePCProperty(TEXT("PlayerInput")) == TEXT("None"),
			TEXT("initial calls run before attaching the local viewport and input"));
		Connection.OnInitialBunchComplete(Controller);
		T.Check(HUD.DescribePCProperty(TEXT("bScriptInitialized")).Equals(TEXT("True"), ESearchCase::IgnoreCase)
			&& HUD.DescribePCProperty(TEXT("Player.Actor")).Contains(TEXT("PlayerController"))
			&& HUD.DescribePCProperty(TEXT("PlayerInput")).Contains(TEXT("PlayerInput")),
			TEXT("client controller initializes its state, viewport and input"));
		if (Placed.IsStatic())
		{
			T.Check(HUD.DescribePCProperty(TEXT("ViewTarget")).Contains(TEXT("DM-Rankin.Mover0")),
				TEXT("initial replication preserves a saved map reference"));
			FUE2NetActor& Mover = Connection.Actors.Add(2);
			Mover.Channel = 2;
			Mover.Class = Connection.GetPackageMap().GetInstanceClass(Placed);
			Mover.bStatic = true;
			Mover.Archetype = Placed;
			FUE2NetValue& Tag = Mover.Properties.Add(TEXT("Tag"));
			Tag.Kind = FUE2NetValue::EKind::Name;
			Tag.N = TEXT("UpdatedFromChannel");
			HUD.ActorOpened(Mover);
			T.Check(HUD.DescribePCProperty(TEXT("ViewTarget.Tag")).Contains(TEXT("UpdatedFromChannel")),
				TEXT("static actor channel updates the original object"));
			HUD.ActorClosed(Mover);
			T.Check(HUD.DescribePCProperty(TEXT("ViewTarget")).Contains(TEXT("DM-Rankin.Mover0")),
				TEXT("closing a mover channel leaves the level's object alive"));
		}
		Connection.State = FUE2NetConnection::EState::Idle;
	}

	// Exercise the network script command hook without a server connection or game viewport.
	const bool bWasFixed = FApp::UseFixedTimeStep();
	{
		FUE2NetConnection Connection;
		FUE2NetScriptHUD ScriptHUD(Connection, nullptr);
		FCall Query(TEXT("Engine.Actor"), TEXT("ConsoleCommand"));
		Query.P.Str(TEXT("IsFullScreen"));
		Query.Go();
		T.Eq(TEXT("Actor.ConsoleCommand IsFullScreen without viewport"), Query.P.ReturnStr(), TEXT("false"));
		auto RunCommand = [](const TCHAR* Command) -> FString
		{
			FCall Call(TEXT("Engine.Actor"), TEXT("ConsoleCommand"));
			Call.P.Str(Command);
			Call.Go();
			return Call.P.ReturnStr();
		};
		const FString Linkers = RunCommand(TEXT("Obj Linkers"));
		T.Check(Linkers.StartsWith(TEXT("Linkers:")) && Linkers.Contains(TEXT("../System/Engine.u (Package Engine): Names="))
			&& !Linkers.Contains(RT.GetGameDir()), TEXT("Obj Linkers lists the virtual game filenames"));
		const TCHAR* EngineDirEntry = PLATFORM_LINUX ? TEXT("[Engine.u]Engine.u") : TEXT("Engine.u");
		T.Eq(TEXT("DIR finds indexed scripts"), RunCommand(TEXT("dir eNgInE.u")), EngineDirEntry);
		T.Eq(TEXT("DIR supports a virtual game path"), RunCommand(TEXT("dir ../System/Engine.u")), EngineDirEntry);
		T.Eq(TEXT("DIR supports the current game directory"), RunCommand(TEXT("dir ./Engine.u")), EngineDirEntry);
		T.Eq(TEXT("DIR normalizes repeated separators and current directory components"),
			RunCommand(TEXT("dir ../System//./Engine.u")), EngineDirEntry);
		T.Eq(TEXT("DIR matches UE2 package patterns"), RunCommand(TEXT("dir ../System/Eng*ne.u")), EngineDirEntry);
		T.Check(RunCommand(TEXT("dir ../Other/*.u")).IsEmpty() && RunCommand(TEXT("dir ../../System/*.u")).IsEmpty()
			&& RunCommand(TEXT("dir ../Maps/../System/*.u")).IsEmpty() && RunCommand(TEXT("dir //System/*.u")).IsEmpty()
			&& RunCommand(TEXT("dir *.ini")).IsEmpty(),
			TEXT("DIR cannot enumerate host paths or configuration files"));
		FCall SystemQuery(TEXT("Core.Object"), TEXT("GetPropertyText"));
		SystemQuery.P.Str(TEXT("Paths"));
		FUSClass* SystemClass = Cls(TEXT("Core.System"));
		for (FUSObject* O : RT.GetMetadata())
		{
			if (O->Class == SystemClass && !(O->Flags & USF_ClassDefault))
			{
				SystemQuery.Go(O);
				break;
			}
		}
		T.Check(SystemQuery.P.ReturnStr().Contains(TEXT("\"../System/*.u\"")) &&
			SystemQuery.P.ReturnStr().Contains(TEXT("\"../Maps/*.ut2\"")), TEXT("Core.System exposes the game search paths"));
		T.Eq(TEXT("GET reads array defaults"), RunCommand(TEXT("get Core.System Paths")), SystemQuery.P.ReturnStr());
		T.Eq(TEXT("GET reports a missing class"), RunCommand(TEXT("get BadClass Thing")), TEXT("Unrecognized class BadClass"));
		T.Eq(TEXT("GET reports a missing property"), RunCommand(TEXT("get Actor NonExistent")), TEXT("Unrecognized property NonExistent"));
		T.Eq(TEXT("GET resolves enum defaults"), RunCommand(TEXT("get Engine.Actor DrawType")), TEXT("DT_Sprite"));
		T.Eq(TEXT("GET reports the mounted cache extension"), RunCommand(TEXT("get Core.System CacheExt")), TEXT(".uxx"));
		if (!GIsEditor)
		{
			FApp::SetUseFixedTimeStep(true);
			RunCommand(TEXT("FixedFPS"));
			T.Check(!FApp::UseFixedTimeStep(), TEXT("bare FixedFPS restores elapsed simulation time"));
		}
	}
	if (!GIsEditor)
	{
		T.Check(FApp::UseFixedTimeStep(), TEXT("disconnect restores the original time step setting"));
		FApp::SetUseFixedTimeStep(bWasFixed);
	}

	// Exercise the native's out array through the VM, with the installation's own script files.
	{
		auto LocalQuery = [](int32 Operation, const TCHAR* File)
		{
			FCall Call(TEXT("Engine.Security"), TEXT("LocalPerform"));
			Call.P.Int(Operation).Str(File).Str(TEXT("")).Skip();
			Call.Go();
			TArray<FString> Values;
			const FUSScriptArray* Array = reinterpret_cast<const FUSScriptArray*>(Call.P.ParmAddr(3));
			if (Array && Array->Data && Array->Num > 0)
			{
				Values.Append(reinterpret_cast<const FString*>(Array->Data), Array->Num);
			}
			return Values;
		};
		// Load the native's own class and parameter declarations before checking for side effects.
		const TArray<FString> Packages = LocalQuery(3, TEXT(""));
		const int32 MetadataBefore = RT.GetMetadata().Num();
		const TArray<FString> UnknownFunction = LocalQuery(1, TEXT("Engine.Actor.NonexistentUScriptTestFunction"));
		T.Check(UnknownFunction.IsEmpty() && RT.GetMetadata().Num() == MetadataBefore,
			TEXT("missing function lookup does not construct unrelated exports"));
		T.Check(Packages.ContainsByPredicate([](const FString& Entry) {
			return Entry.StartsWith(TEXT("Engine:")) && Entry.EndsWith(TEXT(":1"));
		}), TEXT("LocalPerform identifies Engine as containing script"));
		const TArray<FString> Files = LocalQuery(2, TEXT("Engine.u"));
		T.Check(Files.Num() == 1 && Files[0].Len() == 32, TEXT("LocalPerform reads a loaded game file"));
		T.Check(LocalQuery(2, TEXT("Engine")).IsEmpty() && LocalQuery(2, TEXT("DM-Rankin.ut2")).IsEmpty(),
			TEXT("a filename is resolved in System and must specify its extension"));
#if PLATFORM_LINUX
		T.Check(LocalQuery(2, TEXT("ENGINE.U")).IsEmpty() && LocalQuery(2, TEXT("../system/Engine.u")).IsEmpty(),
			TEXT("Linux file opens preserve directory and filename case"));
		T.Check(RT.GetPackageFilenames(TEXT("system"), TEXT("Engine.u")).IsEmpty()
			&& RT.GetPackageFilenames(TEXT("System"), TEXT("ENGINE.U")).Contains(TEXT("Engine.u")),
			TEXT("DIR on Linux matches leaf patterns without changing directory case"));
#endif
		const TArray<FString> CacheFiles = RT.GetPackageFilenames(TEXT("NetCache"), TEXT("*.uxx"));
		auto ReadCacheEntry = [](int32 Index, FString& Guid, FString& Name)
		{
			FCall Query(TEXT("Engine.Actor"), TEXT("GetCacheEntry"));
			Query.P.Int(Index).Str(TEXT("previous")).Str(TEXT("previous"));
			Query.Go();
			Guid = Query.P.GetStr(1);
			Name = Query.P.GetStr(2);
			return Query.Ok() && Query.P.ReturnBool();
		};
		FString CachedGuid, CachedName;
		T.Check(!ReadCacheEntry(-1, CachedGuid, CachedName) && CachedGuid.IsEmpty() && CachedName.IsEmpty()
			&& !ReadCacheEntry(CacheFiles.Num(), CachedGuid, CachedName) && CachedGuid.IsEmpty() && CachedName.IsEmpty(),
			TEXT("GetCacheEntry clears both outputs at the end of the mounted cache or for a negative index"));
		int32 CacheIndex = 0;
		for (const FString& Cached : CacheFiles)
		{
			T.Check(ReadCacheEntry(CacheIndex++, CachedGuid, CachedName) && Cached == CachedGuid + TEXT(".uxx")
				&& CachedName == FPaths::GetCleanFilename(CachedName)
				&& CachedName == FPaths::GetCleanFilename(RT.FindPackageFile(FPaths::GetBaseFilename(CachedName))),
				TEXT("GetCacheEntry names the mounted package without exposing the host path"));
			const TArray<FString> Data = LocalQuery(2, *(FString(TEXT("../NetCache/")) + Cached));
			T.Check(Data.Num() == 1 && Data[0].Len() == 32 && LocalQuery(2, *Cached).IsEmpty(),
				TEXT("LocalPerform resolves only a mounted cache path"));
		}
		T.Check(Files.Num() && LocalQuery(2, TEXT("../System/Engine.u")) == Files &&
			LocalQuery(2, TEXT("./Engine.u")) == Files && LocalQuery(2, TEXT("../System//./Engine.u")) == Files &&
			LocalQuery(2, TEXT("..\\System\\Engine.u")) == Files, TEXT("LocalPerform accepts the game's relative search path"));
		T.Check(LocalQuery(2, TEXT("User.ini")).IsEmpty() && LocalQuery(2, TEXT("../Other/Engine.u")).IsEmpty()
			&& LocalQuery(2, *FPaths::ConvertRelativePathToFull(RT.FindPackageFile(TEXT("Engine")))).IsEmpty(),
			TEXT("LocalPerform rejects unrelated files"));
		const TArray<FString> Disk = LocalQuery(0, TEXT("Engine"));
		const TArray<FString> Memory = LocalQuery(5, TEXT("Engine"));
		const TArray<FString> Guid = LocalQuery(6, TEXT("Engine"));
		T.Check(Disk.Num() == 1 && Memory.Num() == 1 && Guid.Num() == 1 && Disk[0] == Guid[0] + Memory[0],
			TEXT("LocalPerform matches disk and loaded package metadata"));
		auto HasDatabase = [](const FString& Dir) { return IFileManager::Get().FileExists(*(Dir / TEXT("System/Packages.md5"))); };
		if (HasDatabase(RT.GetGameDir()) || RT.GetExtraFolders().ContainsByPredicate(HasDatabase))
		{
			FUSLinker* Database = RT.GetValidationPackage();
			T.Check(Database && Database->Pkg && Database->PackageName == TEXT("Packages")
				&& FPaths::GetCleanFilename(RT.FindPackageFile(TEXT("Packages"))).Equals(TEXT("Packages.md5"), ESearchCase::IgnoreCase)
				&& RT.GetLoadedLinkers().Contains(Database), TEXT("installed validation records have a live linker"));
			T.Check(!LocalQuery(4, TEXT("")).IsEmpty(), TEXT("LocalPerform reads installed package validation records"));
			const TArray<FString> Validation = LocalQuery(2, TEXT("Packages.md5"));
			T.Check(Validation.Num() == 1 && LocalQuery(2, TEXT("../System/Packages.md5")) == Validation
				&& RT.GetPackageFilenames(TEXT("System"), TEXT("*.md5")) == TArray<FString>({TEXT("Packages.md5")})
				&& LocalQuery(2, TEXT("../Other/Packages.md5")).IsEmpty() && LocalQuery(2, TEXT("Other.md5")).IsEmpty(),
				TEXT("the mounted validation database is the only .md5 file available"));
		}
	}

	{
		FStringOutputDevice Captured;
		GLog->AddOutputDevice(&Captured);
		{
			FUSWorld World;
			FUSObject* Object = World.ConstructObject(Cls(TEXT("Core.Object")), nullptr, TEXT("WarnTest"));
			FCall Warn(TEXT("Core.Object"), TEXT("Warn"));
			Warn.P.Str(TEXT("Repeated VM test warning"));
			for (int32 I = 0; I < 100 && Object; ++I)
			{
				Warn.Go(Object);
			}
			World.FlushWarningRepeats();
			if (Object)
			{
				Warn.Go(Object);
				Warn.Go(Object);
			}
		}
		GLog->FlushThreadedLogs();
		GLog->RemoveOutputDevice(&Captured);
		const bool bCounted = Captured.Contains(TEXT("Repeated VM test warning (repeated 99 more times)"))
			&& Captured.Contains(TEXT("Repeated VM test warning (repeated 2 more times)"));
		const int32 Lines = Captured.ReplaceInline(TEXT("Repeated VM test warning"), TEXT(""));
		T.Check(bCounted && Lines == 3, TEXT("Warn reports once and counts repeats across flushes"));
	}

	// ---- actors: spawn, events, Tag/Event chain (Gameplay.Counter x2, Actor.TriggerEvent) ----
	{
		FUSGameWorld W(nullptr, nullptr);
		FString WErr;
		const bool bInit = W.Init(TEXT("DM"), WErr);
		FUSClass* CounterClass = Cls(TEXT("Gameplay.Counter"));
		FUSObject* A = (bInit && CounterClass) ? W.SpawnActor(CounterClass, nullptr, TEXT("CountA"), nullptr, nullptr, nullptr) : nullptr;
		FUSObject* B = (bInit && CounterClass) ? W.SpawnActor(CounterClass, nullptr, TEXT("CountB"), nullptr, nullptr, nullptr) : nullptr;
		T.Check(A && W.Level && A->Outer == W.Level->Outer && USProps().XLevel.Get<FUSObject*>(A)
			&& USProps().XLevel.Get<FUSObject*>(A) == USProps().XLevel.Get<FUSObject*>(W.Level)
			&& (A->ObjectFlags & USFlags::RF_Transactional), TEXT("spawned actors belong to their level package"));
		FUSProperty* Num = CounterClass ? CounterClass->FindPropertyByName(TEXT("NumToCount")) : nullptr;
		if (A && B && Num)
		{
			USProps().Event.Set<FName>(A, TEXT("CountB"));
			*reinterpret_cast<uint8*>(A->Data + Num->Offset) = 2;
			*reinterpret_cast<uint8*>(B->Data + Num->Offset) = 3;
			FUSFunction* Trig = USVM::FindFunction(A, TEXT("Trigger"));
			for (int32 i = 0; i < 2 && Trig; ++i)
			{
				FUSParms P(Trig);
				P.Object(nullptr).Object(nullptr);
				P.Call(A);
			}
			W.Tick(0.1f);
			const int32 NA = *reinterpret_cast<uint8*>(A->Data + Num->Offset);
			const int32 NB = *reinterpret_cast<uint8*>(B->Data + Num->Offset);
			T.Check(NA == 0 && NB == 2, TEXT("actors: Counter A -> TriggerEvent -> Counter B"), FString::Printf(TEXT("A=%d B=%d"), NA, NB));
		}
		else
		{
			T.Check(false, TEXT("actors: spawn Gameplay.Counter"), WErr);
		}
	}

	// ---- bulk load of the stock script packages ----
	{
		const double L0 = FPlatformTime::Seconds();
		int32 Classes = 0, Failed = 0;
		const TCHAR* Pkgs[] = { TEXT("Core"), TEXT("Engine"), TEXT("UnrealGame"), TEXT("XGame"), TEXT("XWeapons"), TEXT("XPickups"),
			TEXT("XEffects"), TEXT("Onslaught"), TEXT("UT2k4Assault"), TEXT("XInterface"), TEXT("GUI2K4"), TEXT("Gameplay"), TEXT("Vehicles") };
		for (const TCHAR* PkgName : Pkgs)
		{
			FUSLinker* L = RT.LoadPackage(PkgName);
			if (!L)
			{
				continue;
			}
			for (int32 Ei = 0; Ei < L->NumExports(); ++Ei)
			{
				if (L->IsTopLevelClass(Ei))
				{
					FUSClass* C = static_cast<FUSClass*>(L->GetExport(Ei));
					++Classes;
					if (!C || !C->EnsureLoaded())
					{
						++Failed;
						if (Failed < 10)
						{
							UE_LOG(LogUScript, Warning, TEXT("UScriptTest: load failed %s: %s"), C ? *C->GetPathName() : TEXT("?"), C ? *C->LoadError : TEXT(""));
						}
					}
				}
			}
		}
		TArray<FString> Gameplay;
		for (const FString& M : RT.GetMissingNatives())
		{
			for (const TCHAR* K : { TEXT("Actor."), TEXT("Pawn."), TEXT("Controller."), TEXT("GameInfo."), TEXT("LevelInfo."), TEXT("Mutator."), TEXT("Inventory."), TEXT("Weapon.") })
			{
				if (M.StartsWith(K))
				{
					Gameplay.Add(M);
				}
			}
		}
		Gameplay.Sort();
		UE_LOG(LogUScript, Display, TEXT("UScriptTest: gameplay natives not implemented yet (%d): %s"), Gameplay.Num(), *FString::Join(Gameplay, TEXT(" ")));
		T.Check(Failed == 0 && Classes > 1000, TEXT("bulk load"), FString::Printf(TEXT("%d classes, %d failed, %.0f ms, %d natives not implemented yet"),
			Classes, Failed, (FPlatformTime::Seconds() - L0) * 1000.0, RT.GetMissingNatives().Num()));
	}

	// ---- interpreter speed ----
	{
		FUSClass* C = Cls(TEXT("Core.Object"));
		FUSFunction* F = Func(C, TEXT("GetItemName"));
		if (F)
		{
			const int32 N = 20000;
			const uint64 Tok0 = USVM::GStatTokens;
			const double S0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < N; ++i)
			{
				FUSParms P(F);
				P.Str(TEXT("Engine.GameInfo.Something"));
				P.Call(C->GetDefaultObject());
			}
			const double Dt = FPlatformTime::Seconds() - S0;
			const uint64 Toks = USVM::GStatTokens - Tok0;
			T.Check(Dt / N < 0.0002, TEXT("perf.GetItemName"), FString::Printf(TEXT("%.2f us per call, %.1f M tokens/s"), Dt / N * 1e6, Toks / Dt / 1e6));
		}
	}

	OutPassed = T.Passed;
	OutFailed = T.Failed;
}

#endif // OPENUT2K4_USCRIPT_ENABLED
