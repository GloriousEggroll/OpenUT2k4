// UScript interpreter: token handlers, function calls, states and latent code (UE2.5 semantics).

#include "UScriptCore.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptPresentation.h"
#include "UScriptRotation.h"
#include "UScriptRuntime.h"
#include "UScriptWorld.h"
#include "../ScriptServer/ArenaScriptServer.h"

namespace USVM
{
	FUSProperty* GProperty = nullptr;
	uint8* GPropAddr = nullptr;
	bool GAbort = false;
	void (*GOnNewObject)(FUSObject*) = nullptr;
	FUSNativeFunc GNatives[4096] = {};
	uint64 GStatCalls = 0;
	uint8* GNetMode = nullptr;
	uint64 GStatTokens = 0;
	uint64 GStatObjectVisits = 0;
	uint64 GStatAborts = 0;
}

namespace
{
	FUSRuntime* GRT = nullptr;
	/** Set by DynArrayLength evaluated as an lvalue (array.Length = N). */
	bool GArrayLengthSet = false;
	/** Incremented by iterator natives when they run a loop. */
	int32 GIteratorRuns = 0;
	int32 GCallDepth = 0;
	int64 GRunaway = 0;
	constexpr int32 MaxCallDepth = 250;
	constexpr int64 MaxRunaway = 10000000;
	constexpr int32 TempBufferSize = 2048;

	/** Bump allocator for script locals (LIFO). */
	struct FUSVMStack
	{
		TArray<uint8*> Blocks;
		int32 Block = 0;
		int64 Used = 0;
		static constexpr int64 BlockSize = 1 << 20;

		struct FMark { int32 Block; int64 Used; };
		FMark Mark() const { return { Block, Used }; }
		void Pop(const FMark& M) { Block = M.Block; Used = M.Used; }
		uint8* Alloc(int64 Size)
		{
			Size = (FMath::Max<int64>(Size, 16) + 15) & ~int64(15);
			if (Size > BlockSize)
			{
				return nullptr;
			}
			if (Blocks.Num() == 0)
			{
				Blocks.Add(static_cast<uint8*>(FMemory::Malloc(BlockSize, 16)));
			}
			if (Used + Size > BlockSize)
			{
				++Block;
				Used = 0;
				if (Block >= Blocks.Num())
				{
					Blocks.Add(static_cast<uint8*>(FMemory::Malloc(BlockSize, 16)));
				}
			}
			uint8* P = Blocks[Block] + Used;
			Used += Size;
			FMemory::Memzero(P, Size);
			return P;
		}
	};
	FUSVMStack GStack;

	// Statement scratch is reused and only its first 64 bytes are cleared.
	// Give nontrivial or large function results their own lifetime instead.
	struct FDiscardedReturn
	{
		FUSVMStack::FMark Mark;
		FUSProperty* Property = nullptr;
		uint8* Data = nullptr;

		bool Prepare(FUSFrame& Stack, FUSFunction* Function, void*& Result)
		{
			Property = Function ? Function->ReturnProperty : nullptr;
			if (!Property || (!Property->NeedsDestruct() && Property->GetSize() <= 64)) return true;
			Mark = GStack.Mark();
			Data = GStack.Alloc(int64(Property->ElementSize) * Property->ArrayDim);
			if (!Data)
			{
				USVM::ScriptError(&Stack, TEXT("Function return value too large"));
				return false;
			}
			Result = Data;
			return true;
		}

		~FDiscardedReturn()
		{
			if (!Data) return;
			Property->DestroyComplete(Data);
			GStack.Pop(Mark);
		}
	};

	/** Typed temporary (zeroed, destroyed with its property when known). */
	struct FTemp
	{
		alignas(16) uint8 Buffer[TempBufferSize];
		FUSExprType Type;
		FTemp() { FMemory::Memzero(Buffer, sizeof(Buffer)); }
		~FTemp() { Destroy(); }
		void Destroy()
		{
			if (Type.Prop)
			{
				Type.Prop->DestroySingle(Buffer);
			}
			else if (Type.Type == EUSType::Str)
			{
				reinterpret_cast<FString*>(Buffer)->~FString();
				new (Buffer) FString();
			}
		}
	};

	TSet<FString> GWarned;

	void ZeroResult(void* Result, const FUSExprType& T)
	{
		if (!Result || !T.IsKnown())
		{
			return;
		}
		if (T.Prop)
		{
			T.Prop->DestroySingle(Result);
			FMemory::Memzero(Result, T.Prop->ElementSize);
		}
		else if (T.Type == EUSType::Str)
		{
			reinterpret_cast<FString*>(Result)->Empty();
		}
		else
		{
			FMemory::Memzero(Result, T.Size());
		}
	}

	FORCEINLINE FUSObject* LiveObject(FUSObject* O)
	{
		return (O && !O->IsPendingKill()) ? O : nullptr;
	}

	bool CheckRunaway(FUSFrame& Stack)
	{
		if (++GRunaway > MaxRunaway)
		{
			USVM::ScriptError(&Stack, TEXT("Runaway loop detected (over 10000000 iterations)"));
			return false;
		}
		return true;
	}

	/** Type cache for Context-on-None and Switch (by code address). */
	TMap<const uint8*, FUSExprType> GTypeCache;
}

// =============================================================================================
// Frame helpers
// =============================================================================================

FName FUSFrame::ReadName()
{
	return GRT->GetName(ReadInt());
}

FUSObject* FUSFrame::ReadObject()
{
	return GRT->ResolveRef(ReadInt());
}

int32 FUSFrame::CodeOffset() const
{
	if (!Node || !Code || Node->Script.Num() == 0)
	{
		return -1;
	}
	return int32(Code - Node->Script.GetData());
}

FString FUSFrame::Describe() const
{
	FString Where = Node ? Node->GetPathName() : FString(TEXT("?"));
	return FString::Printf(TEXT("%s:%04X (%s)"), *Where, FMath::Max(0, CodeOffset()), Object ? *Object->GetName() : TEXT("None"));
}

void FUSFrame::Step(FUSObject* Context, void* Result)
{
	const uint8 B = *Code++;
	++USVM::GStatTokens;
	if (B >= USToken::ExtendedNative)
	{
		FDiscardedReturn Discard;
		if (Result && Result == DiscardResult)
		{
			const int32 Index = B < USToken::FirstNative ? ((B - USToken::ExtendedNative) << 8) | *Code : B;
			if (!Discard.Prepare(*this, GRT->NativeDecls[Index], Result)) return;
		}
		if (FUSNativeFunc F = USVM::GNatives[B]) F(Context, *this, Result);
		else
		{
			extern void USCallMissingNativeByIndex(int32 Index, FUSObject* Self, FUSFrame& Stack, void* Result);
			USCallMissingNativeByIndex(B, Context, *this, Result);
		}
		// The last argument's address is not the native's return value.
		USVM::GProperty = nullptr;
		USVM::GPropAddr = nullptr;
		return;
	}
	if (FUSNativeFunc F = USVM::GNatives[B])
	{
		F(Context, *this, Result);
		return;
	}
	USVM::ScriptError(this, FString::Printf(TEXT("Unknown token 0x%02X"), B));
}

void USVM::ScriptWarn(const FUSFrame* Stack, const FString& Message)
{
	const FString Where = Stack ? Stack->Describe() : FString();
	// once per code location and message, not per object: every new instance of a class (a weapon on each respawn)
	// would repeat its warnings ("Class.Function:Offset (Object)")
	int32 ObjStart = INDEX_NONE;
	const FString Key = (Where.FindLastChar(TEXT('('), ObjStart) ? Where.Left(ObjStart) : Where) + Message;
	if (GWarned.Num() < 4096 && !GWarned.Contains(Key))
	{
		GWarned.Add(Key);
		UE_LOG(LogUScript, Warning, TEXT("%s: %s"), *Where, *Message);
	}
}

void USVM::ScriptError(const FUSFrame* Stack, const FString& Message)
{
	UE_LOG(LogUScript, Error, TEXT("%s: %s (script call aborted)"), Stack ? *Stack->Describe() : TEXT("?"), *Message);
	GAbort = true;
	++GStatAborts;
}

// =============================================================================================
// Missing natives
// =============================================================================================

namespace
{
	bool ReadExpr(FUSStruct* Node, const uint8*& Code, const uint8* End, FUSClass* Ctx, FUSExprType& Type);

	bool ReadFrameExpr(FUSFrame& Stack, const uint8*& Code, FUSClass* Ctx, FUSExprType& Type, const uint8* End = nullptr)
	{
		const uint8* Begin = Stack.Node->Script.GetData();
		const uint8* ScriptEnd = Begin + Stack.Node->Script.Num();
		if (!End)
		{
			End = ScriptEnd;
		}
		if (Code >= Begin && Code < End && End <= ScriptEnd && ReadExpr(Stack.Node, Code, End, Ctx, Type))
		{
			return true;
		}
		USVM::ScriptError(&Stack, TEXT("Invalid or excessively nested script expression"));
		return false;
	}
}

static void USSkipParmsGeneric(FUSFrame& Stack, FUSFunction* Decl)
{
	int32 i = 0;
	while (*Stack.Code != USToken::EndFunctionParms && !USVM::GAbort)
	{
		FTemp T;
		if (Decl && Decl->Parms.IsValidIndex(i))
		{
			T.Type.Prop = Decl->Parms[i];
			T.Type.Type = Decl->Parms[i]->Type;
		}
		else
		{
			const uint8* Peek = Stack.Code;
			if (!ReadFrameExpr(Stack, Peek, Stack.Object ? Stack.Object->Class : nullptr, T.Type))
			{
				return;
			}
		}
		Stack.Step(Stack.Object, T.Buffer);
		++i;
	}
	Stack.Code++;
}

void USCallMissingNative(FUSFunction* Decl, FUSObject* Self, FUSFrame& Stack, void* Result)
{
	if (Decl && Stack.Node == Decl)
	{
		Stack.Code = nullptr; // called from C++ on its own NativeParm script: nothing to skip
	}
	else
	{
		USSkipParmsGeneric(Stack, Decl);
	}
	if (Decl)
	{
		USVM::ScriptWarn(&Stack, FString::Printf(TEXT("native function %s.%s is not implemented"),
			Decl->GetOwnerClass() ? *Decl->GetOwnerClass()->GetName() : TEXT("?"), *Decl->GetName()));
		if (Result && Decl->ReturnProperty)
		{
			Decl->ReturnProperty->DestroySingle(Result);
			FMemory::Memzero(Result, Decl->ReturnProperty->ElementSize);
		}
	}
}

void USCallMissingNativeByIndex(int32 Index, FUSObject* Self, FUSFrame& Stack, void* Result)
{
	FUSFunction* Decl = (Index >= 0 && Index < 4096) ? GRT->NativeDecls[Index] : nullptr;
	if (!Decl)
	{
		USVM::ScriptWarn(&Stack, FString::Printf(TEXT("native %d is not declared by any loaded class"), Index));
	}
	USCallMissingNative(Decl, Self, Stack, Result);
}

// =============================================================================================
// Token handlers
// =============================================================================================

FUSObject* USVM::ConstructScriptObject(FUSObject* Self, FUSFrame& Stack, FUSObject* ClassObj,
	FUSObject* Outer, FName Name, uint32 ObjFlags)
{
	if (!ClassObj || !(ClassObj->Flags & USF_Field) || !ClassObj->Class || ClassObj->Class->Name != TEXT("Class"))
	{
		ScriptWarn(&Stack, TEXT("new: class is None"));
		return nullptr;
	}
	FUSClass* Cls = static_cast<FUSClass*>(ClassObj);
	if (!Cls->EnsureLoaded() || (Cls->ClassFlags & USFlags::CLASS_Abstract))
	{
		ScriptWarn(&Stack, FString::Printf(TEXT("new: cannot create %s"), *Cls->GetName()));
		return nullptr;
	}
	if (GRT->ActorClass && Cls->IsChildOf(GRT->ActorClass))
	{
		ScriptWarn(&Stack, FString::Printf(TEXT("new: %s is an actor (use Spawn)"), *Cls->GetName()));
		return nullptr;
	}
	if (ObjFlags & ~USFlags::RF_ScriptMask)
	{
		ScriptWarn(&Stack, TEXT("new: unsupported object flags"));
	}
	FUSObject* Obj = FUSWorld::ForCall(Self, Stack).ConstructObject(Cls, Outer, Name, ObjFlags & USFlags::RF_ScriptMask);
	if (Obj)
	{
		Obj->Flags |= USF_ScriptOwned;
		if (GOnNewObject) GOnNewObject(Obj);
		if (FUSFunction* Created = FindFunction(Obj, TEXT("Created")))
		{
			ProcessEvent(Obj, Created, nullptr);
		}
	}
	return Obj;
}

namespace USExec
{
	using namespace USVM;

	US_NATIVE(execLocalVariable)
	{
		FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
		GProperty = P;
		GPropAddr = (P && Stack.Locals) ? Stack.Locals + P->Offset : nullptr;
		if (Result && GPropAddr)
		{
			P->CopyComplete(Result, GPropAddr);
		}
	}

	US_NATIVE(execInstanceVariable)
	{
		FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
		GProperty = P;
		if (Self && !Self->Data)
		{
			if (const void* Field = Self->IdentityField(P))
			{
				// Metadata has no script instance layout. Never expose a writable pointer to its identity.
				GPropAddr = nullptr;
				if (Result)
				{
					P->CopySingle(Result, Field);
				}
				return;
			}
		}
		if (Self && !Self->Data && (Self->Flags & USF_Placeholder))
		{
			GRT->MaterializePlaceholder(Self); // a texture's USize ... (the content behind it gives the values)
		}
		if (!P || !Self || !Self->Data || !Self->Class || P->Offset + P->GetSize() > Self->Class->PropertiesSize)
		{
			GPropAddr = nullptr;
			if (P && Self && Self->Class)
			{
				ScriptWarn(&Stack, FString::Printf(TEXT("variable %s does not exist in %s"), *P->GetName(), *Self->GetFullName()));
			}
			return;
		}
		GPropAddr = Self->Data + P->Offset;
		if (Result)
		{
			P->CopyComplete(Result, GPropAddr);
		}
	}

	US_NATIVE(execDefaultVariable)
	{
		FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
		GProperty = P;
		FUSClass* C = Self ? Self->Class : nullptr;
		if (!P || !C || C->Defaults.Num() < P->Offset + P->GetSize())
		{
			GPropAddr = nullptr;
			return;
		}
		GPropAddr = C->Defaults.GetData() + P->Offset;
		if (Result)
		{
			P->CopyComplete(Result, GPropAddr);
		}
	}

	US_NATIVE(execNativeParm)
	{
		FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
		if (P && Stack.Locals)
		{
			GProperty = P;
			GPropAddr = Stack.Locals + P->Offset;
			if (Result)
			{
				P->CopyComplete(Result, GPropAddr);
			}
		}
	}

	US_NATIVE(execReturn)
	{
		// Only reached outside ProcessInternal (malformed code): evaluate and stop.
		Stack.Step(Stack.Object, Result);
	}

	US_NATIVE(execNothing) {}

	US_NATIVE(execEndOfScript)
	{
		Stack.Code = nullptr;
		if (Self && Self->StateFrame && Self->StateFrame->ActiveFrame == &Stack)
		{
			Self->StateFrame->Code = nullptr;
		}
	}

	US_NATIVE(execJump)
	{
		const uint16 Off = Stack.ReadWord();
		if (Stack.Node->Script.GetData() + Off < Stack.Code && !CheckRunaway(Stack))
		{
			return;
		}
		Stack.Code = Stack.Node->Script.GetData() + Off;
	}

	US_NATIVE(execJumpIfNot)
	{
		const uint16 Off = Stack.ReadWord();
		uint32 Value = 0;
		Stack.Step(Stack.Object, &Value);
		if (!Value)
		{
			if (Stack.Node->Script.GetData() + Off < Stack.Code && !CheckRunaway(Stack))
			{
				return;
			}
			Stack.Code = Stack.Node->Script.GetData() + Off;
		}
	}

	US_NATIVE(execStop)
	{
		Stack.Code = nullptr;
		if (Self && Self->StateFrame)
		{
			Self->StateFrame->Code = nullptr;
		}
	}

	US_NATIVE(execAssert)
	{
		const uint16 Line = Stack.ReadWord();
		uint32 Value = 0;
		Stack.Step(Stack.Object, &Value);
		if (!Value)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("Assertion failed, line %d"), Line));
		}
	}

	US_NATIVE(execCase)
	{
		// Fall-through evaluates the case expression (including side effects).
		const uint16 Next = Stack.ReadWord();
		if (Next != 0xFFFF)
		{
			FTemp Ignored;
			const uint8* End = Stack.Code;
			if (ReadFrameExpr(Stack, End, Self ? Self->Class : nullptr, Ignored.Type))
			{
				Stack.Step(Stack.Object, Ignored.Buffer);
			}
		}
	}

	US_NATIVE(execLabelTable)
	{
		for (int32 G = 0; G < 4096; ++G)
		{
			const FName N = Stack.ReadName();
			Stack.ReadInt();
			if (N == NAME_None)
			{
				break;
			}
		}
	}

	US_NATIVE(execGotoLabel)
	{
		USP_GET_NAME(Label);
		if (!USGotoLabel(Self, Label))
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("GotoLabel (%s): label not found"), *Label.ToString()));
		}
	}

	US_NATIVE(execEatString)
	{
		FString Tmp;
		Stack.Step(Stack.Object, &Tmp);
	}

	US_NATIVE(execLet)
	{
		GPropAddr = nullptr;
		GProperty = nullptr;
		GArrayLengthSet = false;
		Stack.Step(Stack.Object, nullptr);
		uint8* Addr = GPropAddr;
		FUSProperty* Prop = GProperty;
		if (GArrayLengthSet)
		{
			GArrayLengthSet = false;
			int32 NewSize = 0;
			Stack.Step(Stack.Object, &NewSize);
			FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(Addr);
			if (A && Prop && Prop->Type == EUSType::Array)
			{
				FUSProperty* Inner = Prop->Inner;
				const int32 ES = Inner->ElementSize;
				NewSize = FMath::Clamp(NewSize, 0, 1 << 24);
				if (NewSize > A->Num)
				{
					if (NewSize > A->Max)
					{
						A->Data = static_cast<uint8*>(FMemory::Realloc(A->Data, int64(NewSize) * ES, 16));
						A->Max = NewSize;
					}
					FMemory::Memzero(A->Data + int64(A->Num) * ES, int64(NewSize - A->Num) * ES);
					A->Num = NewSize;
				}
				else if (NewSize < A->Num)
				{
					if (Inner->NeedsDestruct())
					{
						for (int32 i = NewSize; i < A->Num; ++i)
						{
							Inner->DestroySingle(A->Data + int64(i) * ES);
						}
					}
					A->Num = NewSize;
				}
			}
			return;
		}
		if (!Addr)
		{
			ScriptWarn(&Stack, TEXT("Attempt to assign variable through None"));
			FTemp T;
			const uint8* Peek = Stack.Code;
			if (!ReadFrameExpr(Stack, Peek, Self ? Self->Class : nullptr, T.Type))
			{
				return;
			}
			Stack.Step(Stack.Object, T.Buffer);
			return;
		}
		Stack.Step(Stack.Object, Addr);
	}

	US_NATIVE(execLetBool)
	{
		GPropAddr = nullptr;
		Stack.Step(Stack.Object, nullptr);
		uint32* BoolAddr = reinterpret_cast<uint32*>(GPropAddr);
		uint32 NewValue = 0;
		Stack.Step(Stack.Object, &NewValue);
		if (BoolAddr)
		{
			*BoolAddr = NewValue ? 1u : 0u;
		}
	}

	US_NATIVE(execLetDelegate)
	{
		GPropAddr = nullptr;
		Stack.Step(Stack.Object, nullptr);
		FUSDelegate* Addr = reinterpret_cast<FUSDelegate*>(GPropAddr);
		FUSDelegate D;
		Stack.Step(Stack.Object, &D);
		if (Addr)
		{
			*Addr = D;
		}
	}

	US_NATIVE(execDelegateProperty)
	{
		const FName F = Stack.ReadName();
		if (Result)
		{
			FUSDelegate* D = static_cast<FUSDelegate*>(Result);
			D->FunctionName = F;
			D->Object = F == NAME_None ? nullptr : Self;
		}
	}

	US_NATIVE(execDelegateFunction)
	{
		FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
		const FName DefaultName = Stack.ReadName();
		FUSDelegate* D = (P && Self && Self->Data && P->Offset + int32(sizeof(FUSDelegate)) <= Self->Class->PropertiesSize)
			? reinterpret_cast<FUSDelegate*>(Self->Data + P->Offset) : nullptr;
		if (D && LiveObject(D->Object) && D->Object->Data && !(D->Object->Flags & (USF_Field | USF_Placeholder)) && D->FunctionName != NAME_None)
		{
			if (FUSFunction* F = FindFunction(D->Object, D->FunctionName))
			{
				CallFunction(D->Object, Stack, Result, F);
				return;
			}
		}
		FUSFunction* F = Self ? FindFunction(Self, DefaultName) : nullptr;
		if (F)
		{
			CallFunction(Self, Stack, Result, F);
		}
		else
		{
			USSkipParmsGeneric(Stack, nullptr);
		}
	}

	// A returned struct may own an array or a string. Keep a temporary struct
	// alive through the element read, without making a second copy of the array.
	// Ordinary variables can supply the address directly.
	struct FStructMemberValue
	{
		const FUSVMStack::FMark Mark = GStack.Mark();
		FUSStruct* Owner = nullptr;
		uint8* Buffer = nullptr;
		bool bTemporary = false;

		FStructMemberValue(FUSObject* Self, FUSFrame& Stack, bool bSelectArray)
		{
			if (bSelectArray)
			{
				++Stack.Code; // StructMember
				++GStatTokens;
			}
			FUSProperty* P = static_cast<FUSProperty*>(Stack.ReadObject());
			Owner = P && P->Outer && (P->Outer->Flags & USF_Field) ? static_cast<FUSStruct*>(P->Outer) : nullptr;
			GProperty = nullptr;
			GPropAddr = nullptr;
			if (!Owner || P->Offset < 0 || P->ElementSize <= 0 || P->ArrayDim <= 0 ||
				P->Offset + int64(P->ElementSize) * P->ArrayDim > Owner->PropertiesSize)
			{
				ScriptError(&Stack, TEXT("Invalid struct member"));
				return;
			}
			const uint8 Op = *Stack.Code;
			const bool bDirect = Op == USToken::InstanceVariable || Op == USToken::LocalVariable ||
				Op == USToken::DefaultVariable || Op == USToken::NativeParm;
			if (!bSelectArray || !bDirect)
			{
				Buffer = GStack.Alloc(Owner->PropertiesSize);
				if (!Buffer)
				{
					ScriptError(&Stack, TEXT("Struct value too large"));
					return;
				}
			}
			TGuardValue<void*> ReadTarget(Stack.ArrayOwnerResult, bSelectArray ? Buffer : nullptr);
			Stack.Step(Self, Buffer);
			if (GAbort)
			{
				GProperty = nullptr;
				GPropAddr = nullptr;
				return;
			}
			if (GPropAddr)
			{
				GPropAddr += P->Offset;
			}
			else if (bSelectArray && Buffer)
			{
				GPropAddr = Buffer + P->Offset;
				bTemporary = true;
			}
			GProperty = P;
		}

		~FStructMemberValue()
		{
			if (bTemporary)
			{
				GProperty = nullptr;
				GPropAddr = nullptr;
			}
			if (Buffer) Owner->DestroyValue(Buffer);
			GStack.Pop(Mark);
		}
	};

	US_NATIVE(execArrayElement)
	{
		USP_GET_INT(Index);
		GProperty = nullptr;
		GPropAddr = nullptr;
		TOptional<FStructMemberValue> Member;
		if (Result && *Stack.Code == USToken::StructMember) Member.Emplace(Self, Stack, true);
		else Stack.Step(Self, nullptr);
		if (!GAbort && GProperty && GPropAddr)
		{
			if (Index >= GProperty->ArrayDim || Index < 0)
			{
				ScriptWarn(&Stack, FString::Printf(TEXT("Accessed array '%s' out of bounds (%d/%d)"), *GProperty->GetName(), Index, GProperty->ArrayDim));
				Index = FMath::Clamp(Index, 0, GProperty->ArrayDim - 1);
			}
			GPropAddr += Index * GProperty->ElementSize;
			if (Result) GProperty->CopySingle(Result, GPropAddr);
		}
	}

	// Plain variables can be indexed in place. A function can return an array
	// stored in a local or a temporary struct. Own that result until the final
	// element has been copied, without exporting an address into a dead frame.
	struct FArrayOperand
	{
		TOptional<FStructMemberValue> Member;
		FUSScriptArray Value;
		FUSProperty* TempProp = nullptr;
		bool bUsingTemp = false;

		FArrayOperand(FUSObject* Self, FUSFrame& Stack, bool bRead)
		{
			GProperty = nullptr;
			GPropAddr = nullptr;
			const uint8 Op = *Stack.Code;
			if (bRead && Op == USToken::StructMember)
			{
				Member.Emplace(Self, Stack, true);
				return;
			}
			if (!bRead || Op == USToken::LocalVariable || Op == USToken::InstanceVariable ||
				Op == USToken::DefaultVariable || Op == USToken::NativeParm)
			{
				Stack.Step(Self, nullptr);
				return;
			}
			FUSExprType T;
			const uint8* End = Stack.Code;
			if (!ReadFrameExpr(Stack, End, Self ? Self->Class : nullptr, T)) return;
			if (!T.Prop || T.Type != EUSType::Array || !T.Prop->Inner)
			{
				ScriptError(&Stack, TEXT("Invalid array operand"));
				return;
			}
			TempProp = T.Prop;
			Stack.Step(Self, &Value);
			if (!GPropAddr || GProperty != TempProp)
			{
				bUsingTemp = true;
				GProperty = TempProp;
				GPropAddr = reinterpret_cast<uint8*>(&Value);
			}
		}

		~FArrayOperand()
		{
			if (bUsingTemp)
			{
				GProperty = nullptr;
				GPropAddr = nullptr;
			}
			if (TempProp) TempProp->DestroySingle(&Value);
		}
	};

	US_NATIVE(execDynArrayElement)
	{
		USP_GET_INT(Index);
		FArrayOperand Operand(Self, Stack, Result != nullptr);
		if (!GProperty || !GPropAddr || GProperty->Type != EUSType::Array)
		{
			GPropAddr = nullptr;
			return;
		}
		FUSProperty* ArrayProp = GProperty;
		FUSProperty* Inner = ArrayProp->Inner;
		FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(GPropAddr);
		const int32 ES = Inner->ElementSize;
		if (Index >= A->Num || Index < 0)
		{
			if (Result || Index < 0 || Index > (1 << 24))
			{
				ScriptWarn(&Stack, FString::Printf(TEXT("Accessed array '%s' out of bounds (%d/%d)"), *ArrayProp->GetName(), Index, A->Num));
				GPropAddr = nullptr;
				ZeroResult(Result, FUSExprType{Inner->Type, Inner});
				return;
			}
			// assignment past the end grows the array
			const int32 NewNum = Index + 1;
			if (NewNum > A->Max)
			{
				A->Data = static_cast<uint8*>(FMemory::Realloc(A->Data, int64(NewNum) * ES, 16));
				A->Max = NewNum;
			}
			FMemory::Memzero(A->Data + int64(A->Num) * ES, int64(NewNum - A->Num) * ES);
			A->Num = NewNum;
		}
		GPropAddr = A->Data + int64(Index) * ES;
		GProperty = Inner;
		if (Result)
		{
			Inner->CopySingle(Result, GPropAddr);
		}
	}

	US_NATIVE(execDynArrayLength)
	{
		FArrayOperand Operand(Self, Stack, Result != nullptr);
		FUSScriptArray* A = GProperty && GProperty->Type == EUSType::Array ? reinterpret_cast<FUSScriptArray*>(GPropAddr) : nullptr;
		if (Result)
		{
			*static_cast<int32*>(Result) = A ? A->Num : 0;
		}
		else
		{
			GArrayLengthSet = true;
		}
	}

	US_NATIVE(execDynArrayInsert)
	{
		GProperty = nullptr;
		GPropAddr = nullptr;
		Stack.Step(Self, nullptr);
		FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(GPropAddr);
		FUSProperty* Prop = GProperty;
		USP_GET_INT(Index);
		USP_GET_INT(Count);
		if (!A || !Prop || Prop->Type != EUSType::Array || Count == 0)
		{
			return;
		}
		if (Count < 0 || Count > (1 << 24) - A->Num)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("Attempt to insert %d items at %d in an array of %d"), Count, Index, A->Num));
			return;
		}
		if (Index < 0 || Index > A->Num)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("Attempt to insert %d items at %d in an array of %d"), Count, Index, A->Num));
			Index = FMath::Clamp(Index, 0, A->Num);
		}
		const int32 ES = Prop->Inner->ElementSize;
		const int32 NewNum = A->Num + Count;
		if (NewNum > A->Max)
		{
			A->Data = static_cast<uint8*>(FMemory::Realloc(A->Data, int64(NewNum) * ES, 16));
			A->Max = NewNum;
		}
		FMemory::Memmove(A->Data + int64(Index + Count) * ES, A->Data + int64(Index) * ES, int64(A->Num - Index) * ES);
		FMemory::Memzero(A->Data + int64(Index) * ES, int64(Count) * ES);
		A->Num = NewNum;
	}

	US_NATIVE(execDynArrayRemove)
	{
		GProperty = nullptr;
		GPropAddr = nullptr;
		Stack.Step(Self, nullptr);
		FUSScriptArray* A = reinterpret_cast<FUSScriptArray*>(GPropAddr);
		FUSProperty* Prop = GProperty;
		USP_GET_INT(Index);
		USP_GET_INT(Count);
		if (!A || !Prop || Prop->Type != EUSType::Array || Count == 0)
		{
			return;
		}
		if (Count < 0 || Index < 0 || Index >= A->Num || Count > A->Num - Index)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("Attempt to remove %d items at %d from an array of %d"), Count, Index, A->Num));
			if (Count < 0) return;
			Index = FMath::Clamp(Index, 0, A->Num);
			Count = FMath::Min(Count, A->Num - Index);
			if (Count == 0) return;
		}
		FUSProperty* Inner = Prop->Inner;
		const int32 ES = Inner->ElementSize;
		if (Inner->NeedsDestruct())
		{
			for (int32 i = Index; i < Index + Count; ++i)
			{
				Inner->DestroySingle(A->Data + int64(i) * ES);
			}
		}
		FMemory::Memmove(A->Data + int64(Index) * ES, A->Data + int64(Index + Count) * ES, int64(A->Num - Index - Count) * ES);
		A->Num -= Count;
	}

	US_NATIVE(execNew)
	{
		USP_GET_OBJECT(Outer);
		USP_GET_STR(NameStr);
		USP_GET_INT(ObjFlags);
		USP_GET_OBJECT(ClassObj);
		FUSObject* Obj = ConstructScriptObject(Self, Stack, ClassObj, Outer,
			NameStr.IsEmpty() ? NAME_None : FName(*NameStr), uint32(ObjFlags));
		if (Result) US_RESULT(FUSObject*) = Obj;
	}

	static void ContextSkip(FUSFrame& Stack, void* Result, FUSClass* StaticClass)
	{
		FString Message = TEXT("Accessed None");
		if (GProperty)
		{
			Message += FString::Printf(TEXT(" '%s'"), *GProperty->GetName());
			if (StaticClass)
			{
				Message += FString::Printf(TEXT(" (expected %s)"), *StaticClass->GetPathName());
			}
		}
		ScriptWarn(&Stack, Message);
		GPropAddr = nullptr;
		GProperty = nullptr;
		const uint8* End = Stack.Node->Script.GetData() + Stack.Node->Script.Num();
		if (End - Stack.Code < 3)
		{
			ScriptError(&Stack, TEXT("Incomplete context skip"));
			return;
		}
		const uint16 Skip = Stack.ReadWord();
		const uint8 ResultSize = *Stack.Code++;
		const uint8* Inner = Stack.Code;
		if (Skip > End - Inner)
		{
			ScriptError(&Stack, FString::Printf(TEXT("Context skip extends beyond script (%u bytes, %d remaining)"),
				uint32(Skip), int32(End - Inner)));
			return;
		}
		Stack.Code += Skip;
		if (!Result || ResultSize == 0)
		{
			return;
		}
		FUSExprType* Cached = GTypeCache.Find(Inner);
		FUSExprType T;
		if (Cached)
		{
			T = *Cached;
		}
		else
		{
			const uint8* P = Inner;
			if (!ReadFrameExpr(Stack, P, StaticClass, T, Stack.Code))
			{
				return;
			}
			GTypeCache.Add(Inner, T);
		}
		ZeroResult(Result, T);
	}

	US_NATIVE(execContext)
	{
		FUSObject* NewContext = nullptr;
		GProperty = nullptr;
		Stack.Step(Self, &NewContext);
		if (GAbort)
		{
			return;
		}
		FUSProperty* CtxProp = GProperty;
		if (LiveObject(NewContext))
		{
			Stack.Code += 3;
			Stack.Step(NewContext, Result);
		}
		else
		{
			FUSClass* StaticClass = (CtxProp && CtxProp->Type == EUSType::Object) ? CtxProp->PropertyClass : nullptr;
			ContextSkip(Stack, Result, StaticClass);
		}
	}

	US_NATIVE(execClassContext)
	{
		FUSObject* ClassObj = nullptr;
		GProperty = nullptr;
		Stack.Step(Stack.Object, &ClassObj);
		if (GAbort)
		{
			return;
		}
		FUSClass* C = (ClassObj && (ClassObj->Flags & USF_Field) && ClassObj->Class && ClassObj->Class->Name == TEXT("Class"))
			? static_cast<FUSClass*>(ClassObj) : nullptr;
		FUSObject* DO = C ? C->GetDefaultObject() : nullptr;
		if (DO)
		{
			Stack.Code += 3;
			Stack.Step(DO, Result);
		}
		else
		{
			ContextSkip(Stack, Result, nullptr);
		}
	}

	US_NATIVE(execMetaCast)
	{
		FUSClass* MetaClass = static_cast<FUSClass*>(Stack.ReadObject());
		FUSObject* Castee = nullptr;
		Stack.Step(Stack.Object, &Castee);
		FUSObject* Out = nullptr;
		if (Castee && (Castee->Flags & USF_Field) && Castee->Class && Castee->Class->Name == TEXT("Class"))
		{
			FUSClass* C = static_cast<FUSClass*>(Castee);
			if (C->IsChildOf(MetaClass))
			{
				Out = C;
			}
		}
		if (Result)
		{
			*static_cast<FUSObject**>(Result) = Out;
		}
	}

	US_NATIVE(execDynamicCast)
	{
		FUSClass* C = static_cast<FUSClass*>(Stack.ReadObject());
		FUSObject* Castee = nullptr;
		Stack.Step(Stack.Object, &Castee);
		if (Result)
		{
			*static_cast<FUSObject**>(Result) = (LiveObject(Castee) && Castee->IsA(C)) ? Castee : nullptr;
		}
	}

	US_NATIVE(execSelf)
	{
		if (Result)
		{
			*static_cast<FUSObject**>(Result) = Self;
		}
	}

	US_NATIVE(execSkip)
	{
		Stack.ReadWord();
		Stack.Step(Stack.Object, Result);
	}

	US_NATIVE(execVirtualFunction)
	{
		const FName N = Stack.ReadName();
		FUSFunction* F = FindFunction(Self, N);
		if (!F)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("function %s not found in %s"), *N.ToString(), Self ? *Self->GetFullName() : TEXT("None")));
			USSkipParmsGeneric(Stack, nullptr);
			return;
		}
		CallFunction(Self, Stack, Result, F);
	}

	US_NATIVE(execFinalFunction)
	{
		FUSFunction* F = static_cast<FUSFunction*>(Stack.ReadObject());
		if (!F)
		{
			ScriptWarn(&Stack, TEXT("final function could not be resolved"));
			USSkipParmsGeneric(Stack, nullptr);
			return;
		}
		CallFunction(Self, Stack, Result, F);
	}

	US_NATIVE(execGlobalFunction)
	{
		const FName N = Stack.ReadName();
		FUSFunction* F = FindFunction(Self, N, true);
		if (!F)
		{
			ScriptWarn(&Stack, FString::Printf(TEXT("global function %s not found"), *N.ToString()));
			USSkipParmsGeneric(Stack, nullptr);
			return;
		}
		CallFunction(Self, Stack, Result, F);
	}

	US_NATIVE(execIntConst) { const int32 V = Stack.ReadInt(); if (Result) { *static_cast<int32*>(Result) = V; } }
	US_NATIVE(execFloatConst) { const float V = Stack.ReadFloat(); if (Result) { *static_cast<float*>(Result) = V; } }
	US_NATIVE(execStringConst)
	{
		FString S;
		while (*Stack.Code)
		{
			S.AppendChar(TCHAR(*Stack.Code));
			Stack.Code++;
		}
		Stack.Code++;
		if (Result)
		{
			*static_cast<FString*>(Result) = MoveTemp(S);
		}
	}
	US_NATIVE(execUnicodeStringConst)
	{
		FString S;
		for (;;)
		{
			const uint16 C = Stack.ReadWord();
			if (C == 0)
			{
				break;
			}
			S.AppendChar(TCHAR(C));
		}
		if (Result)
		{
			*static_cast<FString*>(Result) = MoveTemp(S);
		}
	}
	US_NATIVE(execObjectConst) { FUSObject* O = Stack.ReadObject(); if (Result) { *static_cast<FUSObject**>(Result) = O; } }
	US_NATIVE(execNameConst) { const FName N = Stack.ReadName(); if (Result) { *static_cast<FName*>(Result) = N; } }
	US_NATIVE(execRotationConst)
	{
		FUSRotator R;
		R.Pitch = Stack.ReadInt();
		R.Yaw = Stack.ReadInt();
		R.Roll = Stack.ReadInt();
		if (Result)
		{
			*static_cast<FUSRotator*>(Result) = R;
		}
	}
	US_NATIVE(execVectorConst)
	{
		FUSVector V;
		V.X = Stack.ReadFloat();
		V.Y = Stack.ReadFloat();
		V.Z = Stack.ReadFloat();
		if (Result)
		{
			*static_cast<FUSVector*>(Result) = V;
		}
	}
	US_NATIVE(execByteConst) { const uint8 B = *Stack.Code++; if (Result) { *static_cast<uint8*>(Result) = B; } }
	US_NATIVE(execIntConstByte) { const uint8 B = *Stack.Code++; if (Result) { *static_cast<int32*>(Result) = B; } }
	US_NATIVE(execIntZero) { if (Result) { *static_cast<int32*>(Result) = 0; } }
	US_NATIVE(execIntOne) { if (Result) { *static_cast<int32*>(Result) = 1; } }
	US_NATIVE(execTrue) { if (Result) { *static_cast<uint32*>(Result) = 1; } }
	US_NATIVE(execFalse) { if (Result) { *static_cast<uint32*>(Result) = 0; } }
	US_NATIVE(execNoObject) { if (Result) { *static_cast<FUSObject**>(Result) = nullptr; } }

	US_NATIVE(execBoolVariable)
	{
		// VM booleans occupy a whole uint32. Read the value directly, including
		// a member of a struct returned by value which has no lvalue address.
		GPropAddr = nullptr;
		uint32 Value = 0;
		Stack.Step(Self, Result ? &Value : nullptr);
		if (Result) *static_cast<uint32*>(Result) = Value ? 1u : 0u;
	}

	US_NATIVE(execIterator)
	{
		const uint8* CallStart = Stack.Code;
		const int32 Before = GIteratorRuns;
		Stack.Step(Stack.Object, Result);
		if (GIteratorRuns == Before && !GAbort)
		{
			// The end offset follows the iterator call. A None context can skip the whole
			// loop, in which case Stack.Code already points at the next statement.
			const uint8* EndField = CallStart;
			FUSExprType Ignored;
			if (!ReadFrameExpr(Stack, EndField, Self ? Self->Class : nullptr, Ignored))
			{
				return;
			}
			const TArray<uint8>& Script = Stack.Node->Script;
			if (Script.GetData() + Script.Num() - EndField < 2)
			{
				ScriptError(&Stack, TEXT("Missing iterator end offset"));
				return;
			}
			uint16 End;
			FMemory::Memcpy(&End, EndField, sizeof(End));
			if (!Script.IsValidIndex(End) || Script[End] != USToken::IteratorPop || Script.GetData() + End < EndField + sizeof(End))
			{
				ScriptError(&Stack, TEXT("Invalid iterator end offset"));
				return;
			}
			const uint8* Pop = Script.GetData() + End;
			if (Stack.Code != EndField && Stack.Code != Pop && Stack.Code != Pop + 1)
			{
				ScriptError(&Stack, TEXT("Iterator call ended outside its expected boundaries"));
				return;
			}
			Stack.Code = Pop + 1;
		}
	}

	US_NATIVE(execIteratorPop) {}
	US_NATIVE(execIteratorNext) {}

	uint32 GDummyBool = 0;
	static bool StructCompare(FUSFrame& Stack)
	{
		FUSStruct* S = static_cast<FUSStruct*>(Stack.ReadObject());
		const FUSVMStack::FMark M = GStack.Mark();
		uint8* B1 = GStack.Alloc(S ? S->PropertiesSize : 16);
		uint8* B2 = GStack.Alloc(S ? S->PropertiesSize : 16);
		Stack.Step(Stack.Object, B1);
		Stack.Step(Stack.Object, B2);
		const bool bEq = S ? S->IdenticalValue(B1, B2) : false;
		if (S)
		{
			S->DestroyValue(B1);
			S->DestroyValue(B2);
		}
		GStack.Pop(M);
		return bEq;
	}

	US_NATIVE(execStructCmpEq)
	{
		*static_cast<uint32*>(Result ? Result : &GDummyBool) = StructCompare(Stack) ? 1u : 0u;
	}

	US_NATIVE(execStructCmpNe)
	{
		*static_cast<uint32*>(Result ? Result : &GDummyBool) = StructCompare(Stack) ? 0u : 1u;
	}

	US_NATIVE(execStructMember)
	{
		FStructMemberValue Value(Self, Stack, false);
		if (Result && GProperty && Value.Buffer)
		{
			GProperty->CopyComplete(Result, Value.Buffer + GProperty->Offset);
		}
	}

	US_NATIVE(execSwitch)
	{
		const uint8 EncodedSize = *Stack.Code++;
		const uint8* ExprCode = Stack.Code;
		FUSExprType T;
		if (FUSExprType* Cached = GTypeCache.Find(ExprCode))
		{
			T = *Cached;
		}
		else
		{
			const uint8* P = ExprCode;
			if (!ReadFrameExpr(Stack, P, Self ? Self->Class : nullptr, T))
			{
				return;
			}
			GTypeCache.Add(ExprCode, T);
		}
		// A zero width denotes a string. For other values prefer the VM's layout
		// (notably its pointers and names), falling back to the encoded UE2 width.
		if (T.IsKnown() && ((EncodedSize == 0) != (T.Type == EUSType::Str) || T.Size() > TempBufferSize))
		{
			ScriptError(&Stack, TEXT("Invalid switch expression type or size"));
			return;
		}
		if (!EncodedSize) T = FUSExprType{EUSType::Str};
		FTemp SwitchValue;
		SwitchValue.Type = T;
		Stack.Step(Stack.Object, SwitchValue.Buffer);
		for (int32 Guard = 0; Guard < 100000 && !GAbort; ++Guard)
		{
			const int32 Offset = Stack.CodeOffset();
			if (Offset < 0 || Offset > Stack.Node->Script.Num() - 3 || *Stack.Code++ != USToken::Case)
			{
				ScriptError(&Stack, TEXT("Invalid switch case"));
				return;
			}
			const uint16 Next = Stack.ReadWord();
			if (Next == 0xFFFF)
			{
				break;
			}
			FTemp CaseValue;
			CaseValue.Type = T;
			Stack.Step(Stack.Object, CaseValue.Buffer);
			bool bEqual;
			if (T.Type == EUSType::Str)
			{
				bEqual = reinterpret_cast<const FString*>(SwitchValue.Buffer)->Equals(
					*reinterpret_cast<const FString*>(CaseValue.Buffer), ESearchCase::IgnoreCase);
			}
			else if (T.Prop)
			{
				bEqual = T.Prop->IdenticalSingle(SwitchValue.Buffer, CaseValue.Buffer);
			}
			else
			{
				switch (T.Type)
				{
				case EUSType::Name: bEqual = *reinterpret_cast<FName*>(SwitchValue.Buffer) == *reinterpret_cast<FName*>(CaseValue.Buffer); break;
				case EUSType::Byte: bEqual = SwitchValue.Buffer[0] == CaseValue.Buffer[0]; break;
				case EUSType::Object: case EUSType::Class: case EUSType::Pointer:
					bEqual = *reinterpret_cast<void**>(SwitchValue.Buffer) == *reinterpret_cast<void**>(CaseValue.Buffer); break;
				default: bEqual = FMemory::Memcmp(SwitchValue.Buffer, CaseValue.Buffer, T.Size() ? T.Size() : EncodedSize) == 0; break;
				}
			}
			if (bEqual)
			{
				break;
			}
			if (Next <= Offset || !Stack.Node->Script.IsValidIndex(Next))
			{
				ScriptError(&Stack, TEXT("Invalid switch case offset"));
				return;
			}
			Stack.Code = Stack.Node->Script.GetData() + Next;
		}
	}

	US_NATIVE(execExtendedNative)
	{
		const int32 Index = ((Stack.Code[-1] - USToken::ExtendedNative) << 8) | *Stack.Code;
		Stack.Code++;
		if (FUSNativeFunc F = GNatives[Index])
		{
			F(Self, Stack, Result);
		}
		else
		{
			USCallMissingNativeByIndex(Index, Self, Stack, Result);
		}
	}

	// ---- primitive casts ----
	US_NATIVE(execPrimitiveCast)
	{
		const uint8 Cast = *Stack.Code++;
		switch (Cast)
		{
		case 0x39: // RotatorToVector
		{
			USP_GET_ROTATOR(R);
			if (Result) { *static_cast<FUSVector*>(Result) = USRotation::GetAxes(R).X; }
			return;
		}
		case 0x3A: { USP_GET_BYTE(B); if (Result) { *static_cast<int32*>(Result) = B; } return; }
		case 0x3B: { USP_GET_BYTE(B); if (Result) { *static_cast<uint32*>(Result) = B ? 1u : 0u; } return; }
		case 0x3C: { USP_GET_BYTE(B); if (Result) { *static_cast<float*>(Result) = B; } return; }
		case 0x3D: { USP_GET_INT(I); if (Result) { *static_cast<uint8*>(Result) = uint8(I); } return; }
		case 0x3E: { USP_GET_INT(I); if (Result) { *static_cast<uint32*>(Result) = I ? 1u : 0u; } return; }
		case 0x3F: { USP_GET_INT(I); if (Result) { *static_cast<float*>(Result) = float(I); } return; }
		case 0x40: { USP_GET_UBOOL(B); if (Result) { *static_cast<uint8*>(Result) = B ? 1 : 0; } return; }
		case 0x41: { USP_GET_UBOOL(B); if (Result) { *static_cast<int32*>(Result) = B ? 1 : 0; } return; }
		case 0x42: { USP_GET_UBOOL(B); if (Result) { *static_cast<float*>(Result) = B ? 1.f : 0.f; } return; }
		case 0x43: { USP_GET_FLOAT(F); if (Result) { *static_cast<uint8*>(Result) = uint8(USToInt(F)); } return; }
		case 0x44: { USP_GET_FLOAT(F); if (Result) { *static_cast<int32*>(Result) = USToInt(F); } return; }
		case 0x45: { USP_GET_FLOAT(F); if (Result) { *static_cast<uint32*>(Result) = F != 0.f ? 1u : 0u; } return; }
		case 0x46: case 0x47: { USP_GET_OBJECT(O); if (Result) { *static_cast<uint32*>(Result) = LiveObject(O) ? 1u : 0u; } return; }
		case 0x48: { USP_GET_NAME(N); if (Result) { *static_cast<uint32*>(Result) = N != NAME_None ? 1u : 0u; } return; }
		case 0x49: { USP_GET_STR(S); if (Result) { *static_cast<uint8*>(Result) = uint8(FCString::Atoi(*S)); } return; }
		case 0x4A: { USP_GET_STR(S); if (Result) { *static_cast<int32*>(Result) = FCString::Atoi(*S); } return; }
		case 0x4B:
		{
			USP_GET_STR(S);
			uint32 V;
			if (S.Equals(TEXT("True"), ESearchCase::IgnoreCase)) { V = 1; }
			else if (S.Equals(TEXT("False"), ESearchCase::IgnoreCase)) { V = 0; }
			else { V = FCString::Atoi(*S) != 0 ? 1u : 0u; }
			if (Result) { *static_cast<uint32*>(Result) = V; }
			return;
		}
		case 0x4C: { USP_GET_STR(S); if (Result) { *static_cast<float*>(Result) = FCString::Atof(*S); } return; }
		case 0x4D:
		{
			USP_GET_STR(S);
			TArray<FString> Parts;
			S.ParseIntoArray(Parts, TEXT(","), false);
			FUSVector V;
			if (Parts.Num() > 0) { V.X = FCString::Atof(*Parts[0]); }
			if (Parts.Num() > 1) { V.Y = FCString::Atof(*Parts[1]); }
			if (Parts.Num() > 2) { V.Z = FCString::Atof(*Parts[2]); }
			if (Result) { *static_cast<FUSVector*>(Result) = V; }
			return;
		}
		case 0x4E:
		{
			USP_GET_STR(S);
			TArray<FString> Parts;
			S.ParseIntoArray(Parts, TEXT(","), false);
			FUSRotator R;
			if (Parts.Num() > 0) { R.Pitch = FCString::Atoi(*Parts[0]); }
			if (Parts.Num() > 1) { R.Yaw = FCString::Atoi(*Parts[1]); }
			if (Parts.Num() > 2) { R.Roll = FCString::Atoi(*Parts[2]); }
			if (Result) { *static_cast<FUSRotator*>(Result) = R; }
			return;
		}
		case 0x4F: { USP_GET_VECTOR(V); if (Result) { *static_cast<uint32*>(Result) = (V.X != 0.f || V.Y != 0.f || V.Z != 0.f) ? 1u : 0u; } return; }
		case 0x50:
		{
			USP_GET_VECTOR(V);
			if (Result) { *static_cast<FUSRotator*>(Result) = USRotation::OfDirection(V); }
			return;
		}
		case 0x51: { USP_GET_ROTATOR(R); if (Result) { *static_cast<uint32*>(Result) = (R.Pitch || R.Yaw || R.Roll) ? 1u : 0u; } return; }
		case 0x52: { USP_GET_BYTE(B); if (Result) { *static_cast<FString*>(Result) = FString::FromInt(B); } return; }
		case 0x53: { USP_GET_INT(I); if (Result) { *static_cast<FString*>(Result) = FString::FromInt(I); } return; }
		case 0x54: { USP_GET_UBOOL(B); if (Result) { *static_cast<FString*>(Result) = B ? TEXT("True") : TEXT("False"); } return; }
		case 0x55: { USP_GET_FLOAT(F); if (Result) { *static_cast<FString*>(Result) = FString::Printf(TEXT("%.2f"), F); } return; }
		case 0x56: { USP_GET_OBJECT(O); if (Result) { *static_cast<FString*>(Result) = O ? O->GetPathName() : FString(TEXT("None")); } return; }
		case 0x57: { USP_GET_NAME(N); if (Result) { *static_cast<FString*>(Result) = N.ToString(); } return; }
		case 0x58: { USP_GET_VECTOR(V); if (Result) { *static_cast<FString*>(Result) = FString::Printf(TEXT("%.2f,%.2f,%.2f"), V.X, V.Y, V.Z); } return; }
		case 0x59: { USP_GET_ROTATOR(R); if (Result) { *static_cast<FString*>(Result) = FString::Printf(TEXT("%d,%d,%d"), R.Pitch & 65535, R.Yaw & 65535, R.Roll & 65535); } return; }
		default:
			ScriptError(&Stack, FString::Printf(TEXT("unknown cast 0x%02X"), Cast));
			return;
		}
	}
}

// =============================================================================================
// Calls
// =============================================================================================

FUSFunction* USVM::FindFunction(const FUSObject* Self, FName Name, bool bGlobal)
{
	if (!Self || !Self->Class)
	{
		return nullptr;
	}
	if (!bGlobal && Self->StateFrame && Self->StateFrame->StateNode && Self->StateFrame->StateNode != Self->Class)
	{
		if (FUSFunction* const* F = Self->StateFrame->StateNode->FuncMap.Find(Name))
		{
			return *F;
		}
	}
	return Self->Class->FindFunction(Name);
}

uint64 USVM::GetProbe(FName Event)
{
	static const TMap<FName, int32> Bits = []
	{
		static const TPair<const TCHAR*, int32> All[] = {
			{ TEXT("Destroyed"), 1 }, { TEXT("GainedChild"), 2 }, { TEXT("LostChild"), 3 }, { TEXT("Trigger"), 6 }, { TEXT("UnTrigger"), 7 },
			{ TEXT("Timer"), 8 }, { TEXT("HitWall"), 9 }, { TEXT("Falling"), 10 }, { TEXT("Landed"), 11 }, { TEXT("PhysicsVolumeChange"), 12 },
			{ TEXT("Touch"), 13 }, { TEXT("UnTouch"), 14 }, { TEXT("Bump"), 15 }, { TEXT("BaseChange"), 18 }, { TEXT("Attach"), 19 },
			{ TEXT("Detach"), 20 }, { TEXT("ZoneChange"), 23 }, { TEXT("AnimEnd"), 24 }, { TEXT("EndedRotation"), 25 },
			{ TEXT("EncroachingOn"), 27 }, { TEXT("EncroachedBy"), 28 }, { TEXT("HeadVolumeChange"), 30 }, { TEXT("PostTouch"), 31 },
			{ TEXT("MayFall"), 33 }, { TEXT("Tick"), 36 }, { TEXT("PlayerTick"), 37 }, { TEXT("ModifyVelocity"), 38 }, { TEXT("SeePlayer"), 40 },
			{ TEXT("EnemyNotVisible"), 41 }, { TEXT("HearNoise"), 42 }, { TEXT("UpdateEyeHeight"), 43 }, { TEXT("SeeMonster"), 44 },
			{ TEXT("SpecialHandling"), 46 }, { TEXT("NotifyBump"), 48 }, { TEXT("NotifyPhysicsVolumeChange"), 49 }, { TEXT("AIHearSound"), 50 },
			{ TEXT("NotifyHeadVolumeChange"), 51 }, { TEXT("NotifyLanded"), 52 }, { TEXT("NotifyHitWall"), 53 }, { TEXT("PostNetReceive"), 54 },
			{ TEXT("PreBeginPlay"), 55 }, { TEXT("BeginPlay"), 56 }, { TEXT("PostBeginPlay"), 57 }, { TEXT("PrepareForMove"), 62 },
		};
		TMap<FName, int32> Out;
		for (const TPair<const TCHAR*, int32>& Its : All)
		{
			Out.Add(FName(Its.Key), Its.Value);
		}
		return Out;
	}();
	const int32* const Bit = Bits.Find(Event);
	return Bit ? uint64(1) << *Bit : 0;
}

bool USVM::IsProbing(const FUSObject* Self, FName FuncName)
{
	const FUSStateFrame* const SF = Self->StateFrame;
	if (!SF)
	{
		return true;
	}
	const uint64 Off = SF->Disabled | (SF->StateNode && SF->StateNode != Self->Class ? ~SF->StateNode->IgnoreMask : 0);
	return Off == 0 || (Off & GetProbe(FuncName)) == 0;
}

static void USProcessInternal(FUSObject* Self, FUSFrame& Stack, void* Result)
{
	FUSFunction* F = static_cast<FUSFunction*>(Stack.Node);
	const bool bSingular = (F->FunctionFlags & USFlags::FUNC_Singular) != 0;
	if (bSingular && (Self->Flags & USF_InSingular))
	{
		return;
	}
	if (!USVM::IsProbing(Self, F->Name))
	{
		return;
	}
	// UE2NetPlay saves and transmits movement at physics-step frequency. Do
	// not start a second saved-move queue from the controller's frame tick.
	// Only the Engine base implementation belongs to native movement. A
	// mod's overrides and its calls around Super still run normally.
	if (F->Name == TEXT("ReplicateMove") && Self->World && Self->World->ReplicatesLocalMovement(Self)
		&& F->Outer && F->Outer->Name == TEXT("PlayerController") && F->Outer->GetPackageName() == TEXT("Engine"))
	{
		return;
	}
	if (bSingular)
	{
		Self->Flags |= USF_InSingular;
	}
	alignas(16) uint8 Buffer[TempBufferSize];
	TGuardValue<void*> Statements(Stack.DiscardResult, Buffer);
	const uint8* End = F->Script.GetData() + F->Script.Num();
	while (!USVM::GAbort && Stack.Code && Stack.Code < End && *Stack.Code != USToken::Return)
	{
		FMemory::Memzero(Buffer, 64);
		Stack.Step(Self, Buffer);
	}
	if (!USVM::GAbort && Stack.Code && Stack.Code < End)
	{
		Stack.Code++;
		USVM::GProperty = nullptr;
		USVM::GPropAddr = nullptr;
		Stack.Step(Self, Result);
	}
	if (bSingular)
	{
		Self->Flags &= ~USF_InSingular;
	}
}

bool USVM::IsSkippedOnProxy(const FUSObject* Self, const FUSFunction* Function)
{
	// UE2: on a client, an actor that is only a simulated (or dumb) proxy of the server's runs simulated script functions
	// only; natives and static functions always run
	return Function && !(Function->FunctionFlags & (USFlags::FUNC_Simulated | USFlags::FUNC_Static | USFlags::FUNC_Native)) && IsProxy(Self);
}

bool USVM::IsNetFunction(const FUSFunction* Function)
{
	// the replication of a function is declared on its first declaration: overrides inherit it
	int32 Guard = 0;
	for (const FUSField* F = Function; F && Guard < 32; F = F->SuperField, ++Guard)
	{
		if (static_cast<const FUSFunction*>(F)->FunctionFlags & USFlags::FUNC_Net)
		{
			return true;
		}
	}
	return false;
}

bool USVM::EvalNetCondition(FUSObject* Self, const FUSFunction* Function)
{
	// the condition is the first declaration's (overrides inherit the replication)
	const FUSFunction* Decl = nullptr;
	int32 Guard = 0;
	for (const FUSField* F = Function; F && Guard < 32; F = F->SuperField, ++Guard)
	{
		if (static_cast<const FUSFunction*>(F)->FunctionFlags & USFlags::FUNC_Net)
		{
			Decl = static_cast<const FUSFunction*>(F);
		}
	}
	return Decl && EvalCondition(Self, Decl->GetOwnerClass(), Decl->RepOffset);
}

bool USVM::EvalCondition(FUSObject* Self, FUSClass* Owner, uint16 RepOffset)
{
	if (!Self || !Self->Data || !Owner || RepOffset == 0xFFFF || int32(RepOffset) >= Owner->Script.Num())
	{
		return false;
	}
	// The condition reads the proxy's actual state, including the replicated bNetOwner.
	const bool bOldAbort = GAbort;
	GAbort = false;
	uint32 Value = 0;
	FUSFrame Frame(Self, Owner, Owner->Script.GetData() + RepOffset, nullptr);
	Frame.Step(Self, &Value);
	const bool bFailed = GAbort;
	GAbort = bOldAbort;
	return !bFailed && Value != 0;
}

bool USVM::IsProxy(const FUSObject* Self)
{
	if (!Self || !(Self->Flags & USF_Actor) || !Self->Data)
	{
		return false;
	}
	static FUSClass* ForClass = nullptr;
	static FUSProperty* RoleProp = nullptr;
	FUSClass* ActorClass = FUSRuntime::Get().ActorClass;
	if (ForClass != ActorClass)
	{
		ForClass = ActorClass;
		RoleProp = ActorClass ? ActorClass->FindPropertyByName(FName(TEXT("Role"))) : nullptr;
	}
	return RoleProp && Self->Data[RoleProp->Offset] < 3; // < ROLE_AutonomousProxy
}

/** What runs when Function is called on Self: in our own games C++ of ours stands for a few script functions. */
static FUSFunction* USForWorldOf(const FUSObject* Self, FUSFunction* Function)
{
	return Function && Function->InOwnGames && Self && Self->World && Self->World->AsGameWorld() ? Function->InOwnGames.Get() : Function;
}

static void USRunScript(const FUSFunction* Function, FUSObject* Self, FUSFrame& Stack, void* Result)
{
	if (Function->Around) Function->Around(true);
	if (USVM::GNetMode)
	{
		const TGuardValue<uint8> Mode(*USVM::GNetMode, Function->bAlone ? 0 : 1);
		USProcessInternal(Self, Stack, Result);
	}
	else
	{
		USProcessInternal(Self, Stack, Result);
	}
	if (Function->Around) Function->Around(false);
}

void USVM::CallFunction(FUSObject* Self, FUSFrame& Stack, void* Result, FUSFunction* Function)
{
	Function = USForWorldOf(Self, Function);
	++GStatCalls;
	FDiscardedReturn Discard;
	if (Result && Result == Stack.DiscardResult && !Discard.Prepare(Stack, Function, Result)) return;
	// a replicated function the world sends to the other side (the UE2 client mirror: ServerStartFire ... on actors our
	// connection owns) instead of running it here
	const bool bRemote = Self && Self->World && IsNetFunction(Function) && Self->World->IsRemoteCall(Self, Function);
	if (!bRemote && IsSkippedOnProxy(Self, Function))
	{
		USSkipParmsGeneric(Stack, Function);
		return;
	}
	if ((Function->FunctionFlags & USFlags::FUNC_Native) && !(bRemote && Self->World->SendsNatives()))
	{
		if (Function->Func)
		{
			Function->Func(Self, Stack, Result);
		}
		else
		{
			USCallMissingNative(Function, Self, Stack, Result);
		}
		GProperty = nullptr;
		GPropAddr = nullptr;
		return;
	}
	if (!Self || (!Self->Data && !(Function->FunctionFlags & USFlags::FUNC_Static)))
	{
		// A final static helper can be called through any object, including a
		// package or class. Only instance functions require property storage.
		USSkipParmsGeneric(Stack, Function);
		return;
	}
	if (GCallDepth >= MaxCallDepth)
	{
		ScriptError(&Stack, FString::Printf(TEXT("Infinite script recursion (%d calls) calling %s"), GCallDepth, *Function->GetName()));
		USSkipParmsGeneric(Stack, Function);
		return;
	}
	if (!CheckRunaway(Stack))
	{
		return;
	}
	const FUSVMStack::FMark Mark = GStack.Mark();
	uint8* Locals = GStack.Alloc(Function->PropertiesSize);
	if (!Locals)
	{
		ScriptError(&Stack, TEXT("function locals too large"));
		return;
	}
	TArray<FUSOutParm, TInlineAllocator<8>> Outs;
	int32 ParmIndex = 0;
	while (*Stack.Code != USToken::EndFunctionParms && !GAbort)
	{
		FUSProperty* P = Function->Parms.IsValidIndex(ParmIndex) ? Function->Parms[ParmIndex] : nullptr;
		if (!P)
		{
			// extra argument: evaluate and drop
			FTemp T;
			const uint8* Peek = Stack.Code;
			if (!ReadFrameExpr(Stack, Peek, Stack.Object ? Stack.Object->Class : nullptr, T.Type))
			{
				break;
			}
			Stack.Step(Stack.Object, T.Buffer);
			++ParmIndex;
			continue;
		}
		GPropAddr = nullptr;
		Stack.Step(Stack.Object, Locals + P->Offset);
		if ((P->PropertyFlags & USFlags::CPF_OutParm) && GPropAddr)
		{
			FUSOutParm O;
			O.Prop = P;
			O.Addr = GPropAddr;
			Outs.Add(O);
		}
		++ParmIndex;
	}
	Stack.Code++;
	FUSProperty* ReturnedField = nullptr;
	int32 ReturnedOffset = INDEX_NONE;
	if (bRemote)
	{
		if (!GAbort)
		{
			Self->World->CallRemote(Self, Function, Locals);
		}
	}
	else if (!GAbort)
	{
		FUSFrame NewStack(Self, Function, Function->Script.GetData(), Locals, &Stack);
		if (Result && Stack.ArrayOwnerResult == Result) NewStack.ArrayOwnerResult = Result;
		GPropAddr = nullptr;
		GProperty = nullptr;
		++GCallDepth;
		USRunScript(Function, Self, NewStack, Result);
		--GCallDepth;
		// Only a live field inside this instance can be borrowed for the
		// immediate array read. A local or other temporary always uses the copy.
		if (NewStack.ArrayOwnerResult && !GAbort && Self->Data && Self->Class && GPropAddr && GProperty
			&& GProperty->Type == EUSType::Struct && GProperty->Struct && GProperty->ArrayDim == 1
			&& Function->ReturnProperty && Function->ReturnProperty->Type == EUSType::Struct
			&& Function->ReturnProperty->Struct == GProperty->Struct)
		{
			const UPTRINT Offset = reinterpret_cast<UPTRINT>(GPropAddr) - reinterpret_cast<UPTRINT>(Self->Data);
			if (Offset < UPTRINT(Self->Class->PropertiesSize) && GProperty->ElementSize <= Self->Class->PropertiesSize - int32(Offset))
			{
				ReturnedField = GProperty;
				ReturnedOffset = int32(Offset);
			}
		}
		// UE2 copies out parameters back in reverse declaration order, which
		// determines the final value when several of them alias one variable.
		for (int32 Index = Outs.Num() - 1; Index >= 0; --Index)
		{
			const FUSOutParm& O = Outs[Index];
			O.Prop->CopyComplete(O.Addr, Locals + O.Prop->Offset);
		}
	}
	Function->DestroyValue(Locals);
	GStack.Pop(Mark);
	GProperty = ReturnedField;
	GPropAddr = ReturnedField && Self->Data ? Self->Data + ReturnedOffset : nullptr;
}

void USVM::ProcessEvent(FUSObject* Self, FUSFunction* Function, void* Parms)
{
	Function = USForWorldOf(Self, Function);
	TGuardValue<FUSProperty*> SavedProperty(GProperty, nullptr);
	TGuardValue<uint8*> SavedAddress(GPropAddr, nullptr);
	if (!Self || !Function || Self->IsPendingKill() || !IsProbing(Self, Function->Name))
	{
		return;
	}
	if (Self->World && Parms && IsNetFunction(Function) && Self->World->IsRemoteCall(Self, Function))
	{
		Self->World->CallRemote(Self, Function, static_cast<uint8*>(Parms));
		return;
	}
	if (IsSkippedOnProxy(Self, Function))
	{
		return;
	}
	const bool bTop = GCallDepth == 0;
	if (bTop)
	{
		GAbort = false;
		GRunaway = 0;
	}
	if (GCallDepth >= MaxCallDepth)
	{
		UE_LOG(LogUScript, Error, TEXT("Infinite script recursion calling %s"), *Function->GetPathName());
		return;
	}
	++GStatCalls;
	uint8* ParmBytes = static_cast<uint8*>(Parms);
	const bool bNative = (Function->FunctionFlags & USFlags::FUNC_Native) != 0;
	const FUSVMStack::FMark Mark = GStack.Mark();
	uint8* Locals = bNative && ParmBytes ? ParmBytes : GStack.Alloc(Function->PropertiesSize);
	FUSFrame Stack(Self, Function, Function->Script.GetData(), Locals);
	if (!Locals)
	{
		ScriptError(&Stack, TEXT("Function locals too large"));
		if (bTop) GAbort = false;
		return;
	}
	// LinkStruct includes the return property in the function's layout.
	// When the host supplies no parameter block, the frame owns that value.
	alignas(16) uint8 Dummy[TempBufferSize] = {};
	void* ResultAddr = Function->ReturnProperty ? (ParmBytes ? ParmBytes : Locals) + Function->ReturnValueOffset : Dummy;
	++GCallDepth;
	if (bNative)
	{
		if (Function->Func) Function->Func(Self, Stack, ResultAddr);
		else USCallMissingNative(Function, Self, Stack, ResultAddr);
	}
	else
	{
		if (ParmBytes)
		{
			for (FUSProperty* P : Function->Parms)
			{
				P->CopyComplete(Locals + P->Offset, ParmBytes + P->Offset);
			}
		}
		USRunScript(Function, Self, Stack, ResultAddr);
		if (ParmBytes)
		{
			for (FUSProperty* P : Function->Parms)
			{
				if (P->PropertyFlags & USFlags::CPF_OutParm)
				{
					P->CopyComplete(ParmBytes + P->Offset, Locals + P->Offset);
				}
			}
		}
	}
	if (Locals != ParmBytes) Function->DestroyValue(Locals);
	GStack.Pop(Mark);
	--GCallDepth;
	if (bTop)
	{
		GAbort = false;
	}
}

// =============================================================================================
// States
// =============================================================================================

bool USGotoLabel(FUSObject* Obj, FName Label)
{
	FUSStateFrame* SF = Obj ? Obj->StateFrame : nullptr;
	if (!SF)
	{
		return false;
	}
	SF->LatentAction = 0;
	if (Label != NAME_None)
	{
		int32 Guard = 0;
		for (FUSState* S = SF->StateNode; S && Guard < 64; S = static_cast<FUSState*>(S->SuperField), ++Guard)
		{
			if (!S->Class || (S->Class->Name != TEXT("State") && S->Class->Name != TEXT("Class")))
			{
				break;
			}
			if (S->LabelTableOffset == 0xFFFF || S->LabelTableOffset >= S->Script.Num())
			{
				continue;
			}
			const uint8* P = S->Script.GetData() + S->LabelTableOffset;
			if (*P == USToken::LabelTable)
			{
				++P;
			}
			const uint8* End = S->Script.GetData() + S->Script.Num();
			while (P + 8 <= End)
			{
				int32 NameIdx, CodeOff;
				FMemory::Memcpy(&NameIdx, P, 4);
				FMemory::Memcpy(&CodeOff, P + 4, 4);
				P += 8;
				const FName N = GRT->GetName(NameIdx);
				if (N == NAME_None)
				{
					break;
				}
				if (N == Label && CodeOff >= 0 && CodeOff < S->Script.Num())
				{
					SF->CodeNode = S;
					SF->Code = S->Script.GetData() + CodeOff;
					if (SF->ActiveFrame)
					{
						SF->ActiveFrame->Node = S;
						SF->ActiveFrame->Code = SF->Code;
					}
					return true;
				}
			}
		}
	}
	SF->Code = nullptr;
	if (SF->ActiveFrame)
	{
		SF->ActiveFrame->Code = nullptr;
	}
	return false;
}

void USVM::PutState(FUSObject* Self, FName State)
{
	if (!Self || !Self->StateFrame)
	{
		return;
	}
	FUSStateFrame& SF = *Self->StateFrame;
	FUSState* Node = State.IsNone() ? nullptr : Self->Class->FindState(State);
	Node = Node ? Node : Self->Class;
	if (SF.StateNode != Node)
	{
		SF.Disabled = 0;
		SF.StateNode = Node;
		SF.CodeNode = Node;
		SF.Code = nullptr;
		SF.LatentAction = USLatent::None;
	}
}

bool USVM::GotoState(FUSObject* Self, FName NewState, FName Label)
{
	FUSStateFrame* SF = Self ? Self->StateFrame : nullptr;
	if (!SF)
	{
		return false;
	}
	SF->LatentAction = 0;
	const FName OldStateName = (SF->StateNode && SF->StateNode != Self->Class) ? SF->StateNode->Name : NAME_None;
	FUSState* StateNode = nullptr;
	static const FName NAME_Auto(TEXT("Auto"));
	if (NewState == NAME_Auto)
	{
		for (const TPair<FName, FUSState*>& KV : Self->Class->StateMap)
		{
			// the most derived auto state wins (StateMap holds the class's own version of each name): a WeaponLocker begins in LockerPickup, not in Pickup's Pickup
			const FUSClass* const Of = StateNode ? static_cast<const FUSClass*>(StateNode->Outer) : nullptr;
			const FUSClass* const Its = (KV.Value->StateFlags & USFlags::STATE_Auto) ? static_cast<const FUSClass*>(KV.Value->Outer) : nullptr;
			if (Its && (!Of || (Its != Of && Its->IsChildOf(Of))))
			{
				StateNode = KV.Value;
			}
		}
	}
	else if (NewState != NAME_None)
	{
		StateNode = Self->Class->FindState(NewState);
	}
	bool bFound = StateNode != nullptr;
	if (!StateNode)
	{
		NewState = NAME_None;
		StateNode = Self->Class;
	}
	else
	{
		NewState = StateNode->Name;
	}
	// (measured: as long as an object's EndState runs, no GotoState of its own calls EndState. UT2k4Assault.ASGameInfo ends the match from there)
	if (OldStateName != NAME_None && NewState != OldStateName && !SF->bEnding)
	{
		if (FUSFunction* F = FindFunction(Self, TEXT("EndState")))
		{
			SF->bEnding = true;
			SF->bWentOn = false;
			ProcessEvent(Self, F, nullptr);
			SF->bEnding = false;
			if (SF->bWentOn)
			{
				return true; // preempted by a GotoState in EndState (not by one that leads to the same state or to none)
			}
		}
	}
	if (SF->StateNode != StateNode)
	{
		SF->Disabled = 0;
		SF->bWentOn |= StateNode != Self->Class;
	}
	SF->StateNode = StateNode;
	SF->CodeNode = StateNode;
	SF->Code = nullptr;
	if (SF->ActiveFrame)
	{
		SF->ActiveFrame->Node = StateNode;
		SF->ActiveFrame->Code = nullptr;
	}
	if (NewState != NAME_None && NewState != OldStateName)
	{
		if (FUSFunction* F = FindFunction(Self, TEXT("BeginState")))
		{
			FUSState* Before = SF->StateNode;
			ProcessEvent(Self, F, nullptr);
			if (SF->StateNode != Before)
			{
				return true;
			}
		}
	}
	if (bFound)
	{
		static const FName NAME_Begin(TEXT("Begin"));
		USGotoLabel(Self, Label == NAME_None ? NAME_Begin : Label);
	}
	return bFound;
}

void USVM::ProcessState(FUSObject* Self, float DeltaSeconds)
{
	FUSStateFrame* SF = Self ? Self->StateFrame : nullptr;
	if (!SF || !SF->Code || Self->IsPendingKill())
	{
		return;
	}
	// a simulated proxy runs the code of simulated states only (UE2 client)
	if (SF->StateNode && SF->StateNode != Self->Class && !(SF->StateNode->StateFlags & USFlags::STATE_Simulated))
	{
		if (IsProxy(Self))
		{
			return;
		}
	}
	if (SF->LatentAction)
	{
		switch (SF->LatentAction)
		{
		case USLatent::FinishAnim:
			if (const USPresentation::IBody* const Body = Self->World ? Self->World->GetAnimBody(Self) : nullptr)
			{
				if (!Body->IsPlaying(int32(SF->LatentFloat)))
				{
					SF->LatentAction = 0;
				}
			}
			// (one that begins again and again has no end to wait for)
			else if (const USPresentation::FAnim* Anim = USPresentation::FindAnim(Self); !Anim || !Anim->bPlaying || Anim->bLoop)
			{
				SF->LatentAction = 0;
			}
			break;
		case USLatent::FinishInterpolation:
			if (!Self->World || !Self->World->IsInterpolating(Self))
			{
				SF->LatentAction = 0;
			}
			break;
		case USLatent::Sleep:
			// (measured in UT2004: it ends in the frame that comes nearest to its time)
			SF->LatentFloat -= DeltaSeconds;
			if (SF->LatentFloat < 0.5f * DeltaSeconds)
			{
				SF->LatentAction = 0;
			}
			break;
		case USLatent::Generic:
		case USLatent::MoveTo:
			SF->LatentFloat -= DeltaSeconds;
			if (SF->LatentFloat <= 0.f)
			{
				SF->LatentAction = 0;
			}
			break;
		default:
		{
			// (what it does meanwhile may take it to another state)
			const int32 Action = SF->LatentAction;
			if ((!Self->World || Self->World->IsLatentOver(Self, Action, DeltaSeconds)) && SF->LatentAction == Action)
			{
				SF->LatentAction = 0;
			}
			break;
		}
		}
		if (SF->LatentAction || !SF->Code || Self->IsPendingKill())
		{
			return;
		}
	}
	GAbort = false;
	GRunaway = 0;
	FUSFrame Stack(Self, SF->CodeNode ? SF->CodeNode : SF->StateNode, SF->Code, nullptr);
	SF->ActiveFrame = &Stack;
	int32 NumStates = 0;
	FUSStruct* OldNode = Stack.Node;
	alignas(16) uint8 Buffer[TempBufferSize];
	Stack.DiscardResult = Buffer;
	// (a state that never comes to an end goes on in the next step, so that it doesn't hold up all others)
	constexpr int32 MostStatements = 20000;
	for (int32 Statements = 0; !Self->IsPendingKill() && Stack.Code && !SF->LatentAction && !GAbort; ++Statements)
	{
		if (Statements == MostStatements)
		{
			UE_LOG(LogUScript, Warning, TEXT("%s: the code of state %s doesn't come to an end"), *Self->GetName(), SF->StateNode ? *SF->StateNode->GetName() : TEXT("-"));
			break;
		}
		FMemory::Memzero(Buffer, 64);
		Stack.Step(Self, Buffer);
		SF->Code = Stack.Code;
		SF->CodeNode = Stack.Node;
		if (Stack.Node != OldNode)
		{
			OldNode = Stack.Node;
			if (++NumStates > 4)
			{
				break;
			}
		}
	}
	if (GAbort)
	{
		SF->Code = nullptr;
	}
	SF->ActiveFrame = nullptr;
	GAbort = false;
}

// =============================================================================================
// Expression type inference / skipping
// =============================================================================================

namespace
{
	FUSExprType TypeOfProp(FUSProperty* P)
	{
		FUSExprType T;
		if (P)
		{
			T.Type = P->Type;
			T.Prop = P;
		}
		return T;
	}

	FUSExprType Prim(EUSType Ty)
	{
		FUSExprType T;
		T.Type = Ty;
		return T;
	}

	FUSExprType FunctionReturn(FUSFunction* F)
	{
		return (F && F->ReturnProperty) ? TypeOfProp(F->ReturnProperty) : FUSExprType();
	}

	// A failed read leaves Code at End. Recursive operands and parameter lists share this cursor.
	struct FExprReader
	{
		FUSStruct* Node;
		const uint8* Code;
		const uint8* End;
		bool bFailed = false;

		bool Take(int32 Count)
		{
			if (Count > End - Code)
			{
				Code = End;
				bFailed = true;
				return false;
			}
			Code += Count;
			return true;
		}

		template<typename T> T Read()
		{
			T Value{};
			if (Take(sizeof(T)))
			{
				FMemory::Memcpy(&Value, Code - sizeof(T), sizeof(T));
			}
			return Value;
		}

		FUSObject* ReadObject()
		{
			const int32 Index = Read<int32>();
			return bFailed ? nullptr : GRT->ResolveRef(Index);
		}

		FName ReadName()
		{
			const int32 Index = Read<int32>();
			return bFailed ? NAME_None : GRT->GetName(Index);
		}
		FUSExprType Expr(FUSClass* Ctx, int32 Depth);

		void SkipParms(FUSClass* Ctx, int32 Depth)
		{
			for (int32 I = 0; I < 256 && !bFailed && Code < End; ++I)
			{
				if (*Code == USToken::EndFunctionParms)
				{
					++Code;
					return;
				}
				Expr(Ctx, Depth + 1);
			}
			bFailed = true;
		}
	};

	/** ForEachCall's visitors while it walks GCallWalkNode (null otherwise: InferExpr is also used by the interpreter). */
	TFunctionRef<void(const USVM::FCallSite&)>* GCallVisit = nullptr;
	TFunctionRef<void(FUSObject*)>* GObjectVisit = nullptr;
	FUSStruct* GCallWalkNode = nullptr;

	void NoteCall(FUSStruct* Node, FUSFunction* F, FName Name, FUSClass* Ctx, int32 NativeIndex)
	{
		if (GCallVisit && Node == GCallWalkNode)
		{
			USVM::FCallSite Site;
			Site.Function = F;
			Site.Name = Name;
			Site.ContextClass = Ctx;
			Site.NativeIndex = NativeIndex;
			(*GCallVisit)(Site);
		}
	}

	FUSFunction* FindFunctionAnywhere(FName Name, FUSClass* Ctx)
	{
		if (Ctx)
		{
			if (FUSFunction* F = Ctx->FindFunction(Name))
			{
				return F;
			}
			for (const TPair<FName, FUSState*>& KV : Ctx->StateMap)
			{
				if (FUSFunction* const* F = KV.Value->FuncMap.Find(Name))
				{
					return *F;
				}
			}
		}
		return nullptr;
	}
}

FUSExprType FExprReader::Expr(FUSClass* Ctx, int32 Depth)
{
	using namespace USToken;
	if (bFailed || Depth > 512 || Code == End)
	{
		bFailed = true;
		return {};
	}
	const uint8 T = Read<uint8>();
	switch (T)
	{
	case LocalVariable: case InstanceVariable: case DefaultVariable: case NativeParm:
		return TypeOfProp(static_cast<FUSProperty*>(ReadObject()));
	case Return: case GotoLabel: case EatString:
		Expr(Ctx, Depth + 1);
		return FUSExprType();
	case Switch:
		Take(1);
		Expr(Ctx, Depth + 1);
		return FUSExprType();
	case Jump: Take(2); return FUSExprType();
	case JumpIfNot: Take(2); Expr(Ctx, Depth + 1); return FUSExprType();
	case Assert: Take(2); Expr(Ctx, Depth + 1); return FUSExprType();
	case Case:
	{
		const uint16 Off = Read<uint16>();
		if (Off != 0xFFFF)
		{
			Expr(Ctx, Depth + 1);
		}
		return FUSExprType();
	}
	case LabelTable:
		for (int32 G = 0; G < 4096; ++G)
		{
			const FName N = ReadName();
			Take(4);
			if (N == NAME_None)
			{
				break;
			}
		}
		return FUSExprType();
	case Let: case LetBool: case LetDelegate:
		Expr(Ctx, Depth + 1);
		Expr(Ctx, Depth + 1);
		return FUSExprType();
	case DynArrayElement:
	{
		Expr(Ctx, Depth + 1);
		FUSExprType A = Expr(Ctx, Depth + 1);
		return (A.Prop && A.Prop->Type == EUSType::Array) ? TypeOfProp(A.Prop->Inner) : FUSExprType();
	}
	case ArrayElement:
		Expr(Ctx, Depth + 1);
		return Expr(Ctx, Depth + 1);
	case USToken::New:
		Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1);
		return Prim(EUSType::Object);
	case ClassContext: case Context:
	{
		FUSExprType O = Expr(Ctx, Depth + 1);
		Take(3);
		FUSClass* Inner = (O.Prop && (O.Prop->Type == EUSType::Object)) ? O.Prop->PropertyClass
			: (O.Prop && O.Prop->Type == EUSType::Class) ? O.Prop->MetaClass : nullptr;
		return Expr(Inner ? Inner : Ctx, Depth + 1);
	}
	case MetaCast: ReadObject(); Expr(Ctx, Depth + 1); return Prim(EUSType::Class);
	case DynamicCast: ReadObject(); Expr(Ctx, Depth + 1); return Prim(EUSType::Object);
	case EndFunctionParms: case Nothing: case Stop: case IteratorPop: case IteratorNext: case EndOfScript:
		return FUSExprType();
	case Self: case NoObject: return Prim(EUSType::Object);
	case Skip: Take(2); return Expr(Ctx, Depth + 1);
	case VirtualFunction: case GlobalFunction:
	{
		const FName N = ReadName();
		FUSFunction* F = FindFunctionAnywhere(N, Ctx);
		NoteCall(Node, F, N, Ctx, INDEX_NONE);
		SkipParms(Ctx, Depth);
		return FunctionReturn(F);
	}
	case FinalFunction:
	{
		FUSFunction* F = static_cast<FUSFunction*>(ReadObject());
		NoteCall(Node, F, NAME_None, Ctx, INDEX_NONE);
		SkipParms(Ctx, Depth);
		return FunctionReturn(F);
	}
	case IntConst: Take(4); return Prim(EUSType::Int);
	case FloatConst: Take(4); return Prim(EUSType::Float);
	case StringConst:
		while (Read<uint8>() != 0) {}
		return Prim(EUSType::Str);
	case UnicodeStringConst:
		while (Read<uint16>() != 0) {}
		return Prim(EUSType::Str);
	case ObjectConst:
	{
		FUSObject* O = ReadObject();
		if (GObjectVisit && O && Node == GCallWalkNode)
		{
			(*GObjectVisit)(O);
		}
		return Prim(EUSType::Object);
	}
	case NameConst: Take(4); return Prim(EUSType::Name);
	case RotationConst: Take(12); { FUSExprType R = Prim(EUSType::Struct); return R; }
	case VectorConst: Take(12); return Prim(EUSType::Struct);
	case ByteConst: Take(1); return Prim(EUSType::Byte);
	case IntConstByte: Take(1); return Prim(EUSType::Int);
	case IntZero: case IntOne: return Prim(EUSType::Int);
	case True: case False: return Prim(EUSType::Bool);
	case BoolVariable: Expr(Ctx, Depth + 1); return Prim(EUSType::Bool);
	case Iterator: Expr(Ctx, Depth + 1); Take(2); return FUSExprType();
	case StructCmpEq: case StructCmpNe: ReadObject(); Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1); return Prim(EUSType::Bool);
	case StructMember:
	{
		FUSProperty* P = static_cast<FUSProperty*>(ReadObject());
		Expr(Ctx, Depth + 1);
		return TypeOfProp(P);
	}
	case DynArrayLength: Expr(Ctx, Depth + 1); return Prim(EUSType::Int);
	case PrimitiveCast:
	{
		const uint8 C = Read<uint8>();
		Expr(Ctx, Depth + 1);
		switch (C)
		{
		case 0x39: return Prim(EUSType::Struct);
		case 0x3A: case 0x41: case 0x44: case 0x4A: return Prim(EUSType::Int);
		case 0x3B: case 0x3E: case 0x45: case 0x46: case 0x47: case 0x48: case 0x4B: case 0x4F: case 0x51: return Prim(EUSType::Bool);
		case 0x3C: case 0x3F: case 0x42: case 0x4C: return Prim(EUSType::Float);
		case 0x3D: case 0x40: case 0x43: case 0x49: return Prim(EUSType::Byte);
		case 0x4D: case 0x4E: case 0x50: return Prim(EUSType::Struct);
		default: return Prim(EUSType::Str);
		}
	}
	case DynArrayInsert: case DynArrayRemove:
		Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1); Expr(Ctx, Depth + 1);
		return FUSExprType();
	case DelegateFunction:
	{
		FUSProperty* P = static_cast<FUSProperty*>(ReadObject());
		const FName N = ReadName();
		NoteCall(Node, FindFunctionAnywhere(N, Ctx), N, Ctx, INDEX_NONE);
		SkipParms(Ctx, Depth);
		return P ? FunctionReturn(P->DelegateFunction) : FUSExprType();
	}
	case DelegateProperty: Take(4); return Prim(EUSType::Delegate);
	default:
		break;
	}
	int32 Index = -1;
	if (T >= ExtendedNative && T < FirstNative)
	{
		Index = ((T - ExtendedNative) << 8) | Read<uint8>();
	}
	else if (T >= FirstNative)
	{
		Index = T;
	}
	if (Index >= 0)
	{
		NoteCall(Node, GRT->NativeDecls[Index], NAME_None, Ctx, Index);
		SkipParms(Ctx, Depth);
		return FunctionReturn(GRT->NativeDecls[Index]);
	}
	bFailed = true;
	return FUSExprType();
}

namespace
{
	bool ReadExpr(FUSStruct* Node, const uint8*& Code, const uint8* End, FUSClass* Ctx, FUSExprType& Type)
	{
		FExprReader Reader{Node, Code, End};
		Type = Reader.Expr(Ctx, 0);
		Code = Reader.Code;
		if (Reader.bFailed)
		{
			Type = {};
			return false;
		}
		return true;
	}
}

FUSExprType USVM::InferExpr(FUSStruct* Node, const uint8*& Code, FUSClass* Ctx)
{
	if (!Node || Node->Script.IsEmpty())
	{
		return {};
	}
	FUSExprType Type;
	const uint8* End = Node->Script.GetData() + Node->Script.Num();
	if (Code < Node->Script.GetData() || Code >= End || !ReadExpr(Node, Code, End, Ctx, Type))
	{
		Code = End;
		return {};
	}
	return Type;
}

void USVM::ForEachCall(FUSStruct* Node, FUSClass* SelfClass, TFunctionRef<void(const FCallSite&)> Visit, TFunctionRef<void(FUSObject*)> VisitObject)
{
	if (!Node || Node->Script.Num() == 0 || GCallVisit)
	{
		return;
	}
	GCallVisit = &Visit;
	GObjectVisit = &VisitObject;
	GCallWalkNode = Node;
	const uint8* Code = Node->Script.GetData();
	const uint8* End = Code + Node->Script.Num();
	for (int32 Guard = 0; Code < End && Guard < 100000; ++Guard)
	{
		const uint8* Start = Code;
		InferExpr(Node, Code, SelfClass);
		if (Code <= Start || Code > End)
		{
			break;
		}
	}
	GCallVisit = nullptr;
	GObjectVisit = nullptr;
	GCallWalkNode = nullptr;
}

// =============================================================================================
// Disassembler (debugging)
// =============================================================================================

FString USVM::Disassemble(FUSStruct* Node)
{
	FString Out;
	if (!Node)
	{
		return Out;
	}
	const uint8* Code = Node->Script.GetData();
	const uint8* End = Code + Node->Script.Num();
	int32 Guard = 0;
	while (Code < End && Guard++ < 100000)
	{
		const uint8* Start = Code;
		const uint8 T = *Code;
		InferExpr(Node, Code, Node->Class ? nullptr : nullptr);
		FString Hex;
		for (const uint8* P = Start; P < Code && P < Start + 24; ++P)
		{
			Hex += FString::Printf(TEXT("%02X "), *P);
		}
		Out += FString::Printf(TEXT("%04X: [%02X] %s%s\n"), int32(Start - Node->Script.GetData()), T, *Hex, (Code - Start) > 24 ? TEXT("...") : TEXT(""));
		if (Code <= Start)
		{
			break;
		}
	}
	return Out;
}

// =============================================================================================
// Init
// =============================================================================================

void USVM::Init()
{
	GRT = &FUSRuntime::Get();
	using namespace USToken;
	using namespace USExec;
	GNatives[LocalVariable] = &execLocalVariable;
	GNatives[InstanceVariable] = &execInstanceVariable;
	GNatives[DefaultVariable] = &execDefaultVariable;
	GNatives[Return] = &execReturn;
	GNatives[Switch] = &execSwitch;
	GNatives[Jump] = &execJump;
	GNatives[JumpIfNot] = &execJumpIfNot;
	GNatives[Stop] = &execStop;
	GNatives[Assert] = &execAssert;
	GNatives[Case] = &execCase;
	GNatives[Nothing] = &execNothing;
	GNatives[LabelTable] = &execLabelTable;
	GNatives[GotoLabel] = &execGotoLabel;
	GNatives[EatString] = &execEatString;
	GNatives[Let] = &execLet;
	GNatives[DynArrayElement] = &execDynArrayElement;
	GNatives[USToken::New] = &execNew;
	GNatives[ClassContext] = &execClassContext;
	GNatives[MetaCast] = &execMetaCast;
	GNatives[LetBool] = &execLetBool;
	GNatives[EndFunctionParms] = &execNothing;
	GNatives[Self] = &execSelf;
	GNatives[Skip] = &execSkip;
	GNatives[Context] = &execContext;
	GNatives[ArrayElement] = &execArrayElement;
	GNatives[VirtualFunction] = &execVirtualFunction;
	GNatives[FinalFunction] = &execFinalFunction;
	GNatives[IntConst] = &execIntConst;
	GNatives[FloatConst] = &execFloatConst;
	GNatives[StringConst] = &execStringConst;
	GNatives[ObjectConst] = &execObjectConst;
	GNatives[NameConst] = &execNameConst;
	GNatives[RotationConst] = &execRotationConst;
	GNatives[VectorConst] = &execVectorConst;
	GNatives[ByteConst] = &execByteConst;
	GNatives[IntZero] = &execIntZero;
	GNatives[IntOne] = &execIntOne;
	GNatives[True] = &execTrue;
	GNatives[False] = &execFalse;
	GNatives[NativeParm] = &execNativeParm;
	GNatives[NoObject] = &execNoObject;
	GNatives[IntConstByte] = &execIntConstByte;
	GNatives[BoolVariable] = &execBoolVariable;
	GNatives[DynamicCast] = &execDynamicCast;
	GNatives[Iterator] = &execIterator;
	GNatives[IteratorPop] = &execIteratorPop;
	GNatives[IteratorNext] = &execIteratorNext;
	GNatives[StructCmpEq] = &execStructCmpEq;
	GNatives[StructCmpNe] = &execStructCmpNe;
	GNatives[UnicodeStringConst] = &execUnicodeStringConst;
	GNatives[StructMember] = &execStructMember;
	GNatives[DynArrayLength] = &execDynArrayLength;
	GNatives[GlobalFunction] = &execGlobalFunction;
	GNatives[PrimitiveCast] = &execPrimitiveCast;
	GNatives[DynArrayInsert] = &execDynArrayInsert;
	GNatives[DynArrayRemove] = &execDynArrayRemove;
	GNatives[DelegateFunction] = &execDelegateFunction;
	GNatives[DelegateProperty] = &execDelegateProperty;
	GNatives[LetDelegate] = &execLetDelegate;
	GNatives[EndOfScript] = &execEndOfScript;
	for (int32 i = ExtendedNative; i < FirstNative; ++i)
	{
		GNatives[i] = &execExtendedNative;
	}
	USNatives::RegisterCore();
	USNatives::RegisterEngine();
	USNatives::RegisterXGame();
	USServerNatives::Register();
}

void USSkipNativeParms(FUSFrame& Stack)
{
	if (Stack.Node && Stack.Node->Class && Stack.Node->Class->Name == TEXT("Function")
		&& (static_cast<FUSFunction*>(Stack.Node)->FunctionFlags & USFlags::FUNC_Native) && Stack.Code >= Stack.Node->Script.GetData()
		&& Stack.Code < Stack.Node->Script.GetData() + Stack.Node->Script.Num())
	{
		Stack.Code = nullptr;
		return;
	}
	USSkipParmsGeneric(Stack, nullptr);
}

void USFinishParms(FUSFrame& Stack)
{
	if (*Stack.Code == USToken::EndFunctionParms)
	{
		Stack.Code++;
		return;
	}
	// natives called from C++ run on their own NativeParm script, which ends with EX_Nothing
	if (Stack.Node && Stack.Node->Script.Num() && Stack.Code >= Stack.Node->Script.GetData()
		&& Stack.Code < Stack.Node->Script.GetData() + Stack.Node->Script.Num() && *Stack.Code == USToken::Nothing
		&& Stack.Node->Class && Stack.Node->Class->Name == TEXT("Function")
		&& (static_cast<FUSFunction*>(Stack.Node)->FunctionFlags & USFlags::FUNC_Native))
	{
		Stack.Code++;
		return;
	}
	// extra arguments (declaration mismatch): evaluate and drop them
	for (int32 G = 0; G < 64 && *Stack.Code != USToken::EndFunctionParms && !USVM::GAbort; ++G)
	{
		FTemp T;
		const uint8* Peek = Stack.Code;
		if (!ReadFrameExpr(Stack, Peek, Stack.Object ? Stack.Object->Class : nullptr, T.Type))
		{
			return;
		}
		Stack.Step(Stack.Object, T.Buffer);
	}
	Stack.Code++;
}

// =============================================================================================
// Iterator support for natives
// =============================================================================================

/** Runs a native iterator's loop (UE2 PRE_ITERATOR / POST_ITERATOR). Next() stores the next item and returns false when done. */
void USRunIterator(FUSFrame& Stack, TFunctionRef<bool()> Next)
{
	using namespace USVM;
	++GIteratorRuns;
	const uint16 EndOffset = Stack.ReadWord();
	const uint8* StartCode = Stack.Code;
	alignas(16) uint8 Buffer[TempBufferSize];
	TGuardValue<void*> IteratorResult(Stack.DiscardResult, Buffer);
	for (;;)
	{
		if (GAbort || !Next())
		{
			Stack.Code = Stack.Node->Script.GetData() + EndOffset + 1;
			break;
		}
		uint8 B = 0;
		while (!GAbort && (B = *Stack.Code) != USToken::IteratorPop && B != USToken::IteratorNext)
		{
			FMemory::Memzero(Buffer, 64);
			Stack.Step(Stack.Object, Buffer);
		}
		if (GAbort)
		{
			break;
		}
		if (*Stack.Code++ == USToken::IteratorNext)
		{
			if (!CheckRunaway(Stack))
			{
				break;
			}
			Stack.Code = StartCode;
		}
		else
		{
			break; // IteratorPop: break out of the loop
		}
	}
}
#endif // OPENUT2K4_USCRIPT_ENABLED
