// UScript natives of Core.Object (math, strings, vectors/rotators, objects, states, config).
// Bound by Class.FunctionName at load time (the native index comes from the package).

#include "UScriptCore.h"
#if OPENUT2K4_USCRIPT_ENABLED
#include "UScriptRotation.h"
#include "UScriptRuntime.h"
#include "UScriptWorld.h"

// ---------------------------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------------------------

namespace
{
	TMap<TPair<FName, FName>, FUSNativeFunc>& NativeMap()
	{
		static TMap<TPair<FName, FName>, FUSNativeFunc> Map;
		return Map;
	}

	FORCEINLINE FUSObject* Live(FUSObject* O) { return (O && !O->IsPendingKill()) ? O : nullptr; }

	using USRotation::Turn;
	using USRotation::TurnBack;

	/** UE2 FString::Mid / Left / Right clamping. */
	FString UMid(const FString& S, int32 Start, int32 Count)
	{
		// UE2 clamps both endpoints as DWORDs. In particular, InStr's INDEX_NONE
		// used as a start offset yields an empty substring.
		const uint32 First = FMath::Min(uint32(Start), uint32(S.Len()));
		const uint32 End = FMath::Clamp(uint32(Start) + uint32(Count), First, uint32(S.Len()));
		return S.Mid(int32(First), int32(End - First));
	}
	FString ULeft(const FString& S, int32 N) { return S.Left(FMath::Clamp(N, 0, S.Len())); }
	FString URight(const FString& S, int32 N) { return S.Right(FMath::Clamp(N, 0, S.Len())); }

	FQuat ToFQuat(const FUSQuat& Q) { return FQuat(Q.X, Q.Y, Q.Z, Q.W); }
	FUSQuat FromFQuat(const FQuat& Q) { FUSQuat R; R.X = float(Q.X); R.Y = float(Q.Y); R.Z = float(Q.Z); R.W = float(Q.W); return R; }

	void SetStringArray(FUSScriptArray* A, FUSProperty* ArrayProp, const TArray<FString>& Items)
	{
		if (!A)
		{
			return;
		}
		if (ArrayProp && ArrayProp->Type == EUSType::Array)
		{
			ArrayProp->DestroySingle(A);
		}
		else if (A->Data)
		{
			for (int32 i = 0; i < A->Num; ++i)
			{
				reinterpret_cast<FString*>(A->Data)[i].~FString();
			}
			FMemory::Free(A->Data);
			*A = FUSScriptArray();
		}
		if (Items.Num())
		{
			A->Data = static_cast<uint8*>(FMemory::Malloc(sizeof(FString) * Items.Num(), 16));
			FMemory::Memzero(A->Data, sizeof(FString) * Items.Num());
			A->Num = A->Max = Items.Num();
			for (int32 i = 0; i < Items.Num(); ++i)
			{
				reinterpret_cast<FString*>(A->Data)[i] = Items[i];
			}
		}
	}
}

void USCallMissingNative(FUSFunction* Decl, FUSObject* Self, FUSFrame& Stack, void* Result);

namespace
{
	/** Those that only the script game server has, and what script declares them as. */
	TMap<UPTRINT, FUSFunction*>& OnlyOnServers()
	{
		static TMap<UPTRINT, FUSFunction*> Map;
		return Map;
	}
}

bool USNatives::IsOnlyOnServers(FUSNativeFunc Func)
{
	return Func && OnlyOnServers().Contains(UPTRINT(Func));
}

void USNatives::Declare(FUSNativeFunc Func, FUSFunction* Declaration)
{
	if (FUSFunction** const Its = OnlyOnServers().Find(UPTRINT(Func)))
	{
		*Its = Declaration;
	}
}

void USNatives::CallMissing(FUSNativeFunc Func, FUSObject* Self, FUSFrame& Stack, void* Result)
{
	::USCallMissingNative(OnlyOnServers().FindRef(UPTRINT(Func)), Self, Stack, Result);
}

void USNatives::Register(const FUSNativeEntry* Entries, int32 Count, bool bOnlyOnServers)
{
	for (int32 i = 0; bOnlyOnServers && i < Count; ++i)
	{
		OnlyOnServers().Add(UPTRINT(Entries[i].Func), nullptr);
	}
	for (int32 i = 0; i < Count; ++i)
	{
		NativeMap().Add(TPair<FName, FName>(FName(Entries[i].ClassName), FName(Entries[i].FuncName)), Entries[i].Func);
	}
}

FUSNativeFunc USNatives::Find(FName ClassName, FName FuncName)
{
	const FUSNativeFunc* F = NativeMap().Find(TPair<FName, FName>(ClassName, FuncName));
	return F ? *F : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------------------------

namespace USCoreNatives
{
	// ---- float ----
#define FLOAT_BINOP(Name, Expr) US_NATIVE(Name) { USP_GET_FLOAT(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(float) = (Expr); }
#define FLOAT_CMP(Name, Expr) US_NATIVE(Name) { USP_GET_FLOAT(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(uint32) = (Expr) ? 1u : 0u; }
#define FLOAT_ASSIGN(Name, Op) US_NATIVE(Name) { USP_GET_FLOAT_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A Op B; US_RESULT(float) = *A; }
#define FLOAT_UNARY(Name, Expr) US_NATIVE(Name) { USP_GET_FLOAT(A); USP_FINISH; US_RESULT(float) = (Expr); }
	FLOAT_ASSIGN(DivideEqual_FloatFloat, /=)
	FLOAT_ASSIGN(MultiplyEqual_FloatFloat, *=)
	FLOAT_ASSIGN(AddEqual_FloatFloat, +=)
	FLOAT_ASSIGN(SubtractEqual_FloatFloat, -=)
	FLOAT_CMP(NotEqual_FloatFloat, A != B)
	FLOAT_CMP(ComplementEqual_FloatFloat, FMath::Abs(A - B) < 0.0001f)
	FLOAT_CMP(EqualEqual_FloatFloat, A == B)
	FLOAT_CMP(GreaterEqual_FloatFloat, A >= B)
	FLOAT_CMP(LessEqual_FloatFloat, A <= B)
	FLOAT_CMP(Greater_FloatFloat, A > B)
	FLOAT_CMP(Less_FloatFloat, A < B)
	FLOAT_BINOP(Subtract_FloatFloat, A - B)
	FLOAT_BINOP(Add_FloatFloat, A + B)
	FLOAT_BINOP(Multiply_FloatFloat, A * B)
	// (measured: UT2004 computes like the processor, 1 / 0 is infinite and 0 / 0 no number, and mods get along with what follows from that)
	FLOAT_BINOP(Divide_FloatFloat, A / B)
	FLOAT_BINOP(Percent_FloatFloat, fmodf(A, B))
	FLOAT_BINOP(MultiplyMultiply_FloatFloat, powf(A, B))
	FLOAT_BINOP(FMin, A < B ? A : B)
	FLOAT_BINOP(FMax, A > B ? A : B)
	FLOAT_UNARY(Abs, FMath::Abs(A))
	FLOAT_UNARY(Sin, FMath::Sin(A))
	FLOAT_UNARY(Asin, asinf(A))
	FLOAT_UNARY(Cos, FMath::Cos(A))
	FLOAT_UNARY(Acos, acosf(A))
	FLOAT_UNARY(Tan, FMath::Tan(A))
	FLOAT_UNARY(Exp, FMath::Exp(A))
	FLOAT_UNARY(Loge, logf(A))
	FLOAT_UNARY(Sqrt, sqrtf(A))
	FLOAT_UNARY(Square, A * A)
	FLOAT_UNARY(Subtract_PreFloat, -A)
	FLOAT_UNARY(Ceil, float(USToInt(FMath::CeilToFloat(A))))
	FLOAT_UNARY(Round, float(USToInt(FMath::FloorToFloat(A + 0.5f))))
	US_NATIVE(RoundWithFractionalCarry)
	{
		USP_GET_FLOAT(In);
		USP_GET_FLOAT_REF(Fraction);
		USP_FINISH;
		// Newer PlayerController versions retain sub-unit rotation across frames.
		const float Total = In + *Fraction;
		const int32 Rounded = FMath::RoundToInt(Total);
		*Fraction = Total - float(Rounded);
		US_RESULT(int32) = Rounded;
	}
	US_NATIVE(Atan)
	{
		USP_GET_FLOAT(A);
		USP_GET_FLOAT_OPTX(B, 1.f);
		USP_FINISH;
		US_RESULT(float) = FMath::Atan2(A, B);
	}
	US_NATIVE(FRand) { USP_FINISH; US_RESULT(float) = FMath::FRand(); }
	US_NATIVE(RandRange)
	{
		USP_GET_FLOAT(Min); USP_GET_FLOAT(Max); USP_FINISH;
		US_RESULT(float) = Min + (Max - Min) * FMath::FRand();
	}
	US_NATIVE(FClamp) { USP_GET_FLOAT(V); USP_GET_FLOAT(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(float) = V < A ? A : V < B ? V : B; }
	US_NATIVE(Lerp)
	{
		USP_GET_FLOAT(Alpha); USP_GET_FLOAT(A); USP_GET_FLOAT(B); USP_GET_UBOOL_OPTX(bClamp, false); USP_FINISH;
		if (bClamp) { Alpha = Alpha < 0.f ? 0.f : Alpha < 1.f ? Alpha : 1.f; }
		US_RESULT(float) = A + Alpha * (B - A);
	}
	US_NATIVE(Smerp)
	{
		USP_GET_FLOAT(Alpha); USP_GET_FLOAT(A); USP_GET_FLOAT(B); USP_FINISH;
		US_RESULT(float) = A + (3.f * Alpha * Alpha - 2.f * Alpha * Alpha * Alpha) * (B - A);
	}

	// ---- int ----
#define INT_BINOP(Name, Expr) US_NATIVE(Name) { USP_GET_INT(A); USP_GET_INT(B); USP_FINISH; US_RESULT(int32) = (Expr); }
#define INT_CMP(Name, Expr) US_NATIVE(Name) { USP_GET_INT(A); USP_GET_INT(B); USP_FINISH; US_RESULT(uint32) = (Expr) ? 1u : 0u; }
	INT_BINOP(Or_IntInt, A | B)
	INT_BINOP(Xor_IntInt, A ^ B)
	INT_BINOP(And_IntInt, A & B)
	INT_BINOP(GreaterGreaterGreater_IntInt, int32(uint32(A) >> (B & 31)))
	INT_BINOP(GreaterGreater_IntInt, A >> (B & 31))
	INT_BINOP(LessLess_IntInt, int32(uint32(A) << (B & 31)))
	INT_BINOP(Subtract_IntInt, int32(uint32(A) - uint32(B)))
	INT_BINOP(Add_IntInt, int32(uint32(A) + uint32(B)))
	INT_BINOP(Multiply_IntInt, int32(uint32(A) * uint32(B)))
	INT_BINOP(Min, FMath::Min(A, B))
	INT_BINOP(Max, FMath::Max(A, B))
	INT_CMP(NotEqual_IntInt, A != B)
	INT_CMP(EqualEqual_IntInt, A == B)
	INT_CMP(GreaterEqual_IntInt, A >= B)
	INT_CMP(LessEqual_IntInt, A <= B)
	INT_CMP(Greater_IntInt, A > B)
	INT_CMP(Less_IntInt, A < B)
	US_NATIVE(Divide_IntInt)
	{
		USP_GET_INT(A); USP_GET_INT(B); USP_FINISH;
		if (B == 0)
		{
			USVM::ScriptWarn(&Stack, TEXT("Divide by zero"));
			US_RESULT(int32) = 0;
			return;
		}
		US_RESULT(int32) = (A == INT32_MIN && B == -1) ? A : A / B;
	}
	US_NATIVE(Clamp) { USP_GET_INT(V); USP_GET_INT(A); USP_GET_INT(B); USP_FINISH; US_RESULT(int32) = FMath::Clamp(V, A, B); }
	US_NATIVE(Rand) { USP_GET_INT(Max); USP_FINISH; US_RESULT(int32) = Max > 0 ? FMath::RandHelper(Max) : 0; }
	US_NATIVE(SubtractSubtract_Int) { USP_GET_INT_REF(A); USP_FINISH; US_RESULT(int32) = (*A)--; }
	US_NATIVE(AddAdd_Int) { USP_GET_INT_REF(A); USP_FINISH; US_RESULT(int32) = (*A)++; }
	US_NATIVE(SubtractSubtract_PreInt) { USP_GET_INT_REF(A); USP_FINISH; US_RESULT(int32) = --(*A); }
	US_NATIVE(AddAdd_PreInt) { USP_GET_INT_REF(A); USP_FINISH; US_RESULT(int32) = ++(*A); }
	US_NATIVE(SubtractEqual_IntInt) { USP_GET_INT_REF(A); USP_GET_INT(B); USP_FINISH; *A -= B; US_RESULT(int32) = *A; }
	US_NATIVE(AddEqual_IntInt) { USP_GET_INT_REF(A); USP_GET_INT(B); USP_FINISH; *A += B; US_RESULT(int32) = *A; }
	US_NATIVE(DivideEqual_IntFloat) { USP_GET_INT_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A = B != 0.f ? USToInt(*A / B) : 0; US_RESULT(int32) = *A; }
	US_NATIVE(MultiplyEqual_IntFloat) { USP_GET_INT_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A = USToInt(*A * B); US_RESULT(int32) = *A; }
	US_NATIVE(Subtract_PreInt) { USP_GET_INT(A); USP_FINISH; US_RESULT(int32) = -A; }
	US_NATIVE(Complement_PreInt) { USP_GET_INT(A); USP_FINISH; US_RESULT(int32) = ~A; }
	US_NATIVE(ClockwiseFrom_IntInt)
	{
		USP_GET_INT(A); USP_GET_INT(B); USP_FINISH;
		A &= 0xFFFF;
		B &= 0xFFFF;
		US_RESULT(uint32) = (FMath::Abs(A - B) > 32768 ? (A < B) : (A > B)) ? 1u : 0u;
	}

	// ---- byte ----
	US_NATIVE(SubtractSubtract_Byte) { USP_GET_BYTE_REF(A); USP_FINISH; US_RESULT(uint8) = (*A)--; }
	US_NATIVE(AddAdd_Byte) { USP_GET_BYTE_REF(A); USP_FINISH; US_RESULT(uint8) = (*A)++; }
	US_NATIVE(SubtractSubtract_PreByte) { USP_GET_BYTE_REF(A); USP_FINISH; US_RESULT(uint8) = --(*A); }
	US_NATIVE(AddAdd_PreByte) { USP_GET_BYTE_REF(A); USP_FINISH; US_RESULT(uint8) = ++(*A); }
	US_NATIVE(SubtractEqual_ByteByte) { USP_GET_BYTE_REF(A); USP_GET_BYTE(B); USP_FINISH; *A -= B; US_RESULT(uint8) = *A; }
	US_NATIVE(AddEqual_ByteByte) { USP_GET_BYTE_REF(A); USP_GET_BYTE(B); USP_FINISH; *A += B; US_RESULT(uint8) = *A; }
	US_NATIVE(DivideEqual_ByteByte) { USP_GET_BYTE_REF(A); USP_GET_BYTE(B); USP_FINISH; *A = B ? *A / B : *A; US_RESULT(uint8) = *A; }
	US_NATIVE(MultiplyEqual_ByteByte) { USP_GET_BYTE_REF(A); USP_GET_BYTE(B); USP_FINISH; *A = uint8(*A * B); US_RESULT(uint8) = *A; }

	// ---- bool ----
	US_NATIVE(OrOr_BoolBool)
	{
		USP_GET_UBOOL(A);
		USP_GET_SKIP_OFFSET(W);
		if (!A)
		{
			USP_GET_UBOOL(B);
			US_RESULT(uint32) = B ? 1u : 0u;
			Stack.Code++;
		}
		else
		{
			US_RESULT(uint32) = 1;
			Stack.Code += W;
		}
	}
	US_NATIVE(AndAnd_BoolBool)
	{
		USP_GET_UBOOL(A);
		USP_GET_SKIP_OFFSET(W);
		if (A)
		{
			USP_GET_UBOOL(B);
			US_RESULT(uint32) = B ? 1u : 0u;
			Stack.Code++;
		}
		else
		{
			US_RESULT(uint32) = 0;
			Stack.Code += W;
		}
	}
	US_NATIVE(XorXor_BoolBool) { USP_GET_UBOOL(A); USP_GET_UBOOL(B); USP_FINISH; US_RESULT(uint32) = (!A != !B) ? 1u : 0u; }
	US_NATIVE(NotEqual_BoolBool) { USP_GET_UBOOL(A); USP_GET_UBOOL(B); USP_FINISH; US_RESULT(uint32) = (!A != !B) ? 1u : 0u; }
	US_NATIVE(EqualEqual_BoolBool) { USP_GET_UBOOL(A); USP_GET_UBOOL(B); USP_FINISH; US_RESULT(uint32) = (!A == !B) ? 1u : 0u; }
	US_NATIVE(Not_PreBool) { USP_GET_UBOOL(A); USP_FINISH; US_RESULT(uint32) = A ? 0u : 1u; }

	// ---- vector ----
	US_NATIVE(Subtract_PreVector) { USP_GET_VECTOR(A); USP_FINISH; US_RESULT(FUSVector) = FUSVector(-A.X, -A.Y, -A.Z); }
	US_NATIVE(Multiply_VectorFloat) { USP_GET_VECTOR(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(FUSVector) = A * B; }
	US_NATIVE(Multiply_FloatVector) { USP_GET_FLOAT(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(FUSVector) = B * A; }
	US_NATIVE(Multiply_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(FUSVector) = FUSVector(A.X * B.X, A.Y * B.Y, A.Z * B.Z); }
	US_NATIVE(Divide_VectorFloat) { USP_GET_VECTOR(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(FUSVector) = A * (1.f / B); }
	US_NATIVE(Add_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(FUSVector) = A + B; }
	US_NATIVE(Subtract_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(FUSVector) = A - B; }
	US_NATIVE(LessLess_VectorRotator) { USP_GET_VECTOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(FUSVector) = TurnBack(A, B); }
	US_NATIVE(GreaterGreater_VectorRotator) { USP_GET_VECTOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(FUSVector) = Turn(A, B); }
	US_NATIVE(EqualEqual_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(uint32) = (A.X == B.X && A.Y == B.Y && A.Z == B.Z) ? 1u : 0u; }
	US_NATIVE(NotEqual_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(uint32) = (A.X != B.X || A.Y != B.Y || A.Z != B.Z) ? 1u : 0u; }
	US_NATIVE(Dot_VectorVector) { USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(float) = A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
	US_NATIVE(Cross_VectorVector)
	{
		USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH;
		US_RESULT(FUSVector) = FUSVector(A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X);
	}
	US_NATIVE(MultiplyEqual_VectorFloat) { USP_GET_VECTOR_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A = *A * B; US_RESULT(FUSVector) = *A; }
	US_NATIVE(MultiplyEqual_VectorVector) { USP_GET_VECTOR_REF(A); USP_GET_VECTOR(B); USP_FINISH; *A = FUSVector(A->X * B.X, A->Y * B.Y, A->Z * B.Z); US_RESULT(FUSVector) = *A; }
	US_NATIVE(DivideEqual_VectorFloat) { USP_GET_VECTOR_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A = *A * (1.f / B); US_RESULT(FUSVector) = *A; }
	US_NATIVE(AddEqual_VectorVector) { USP_GET_VECTOR_REF(A); USP_GET_VECTOR(B); USP_FINISH; *A = *A + B; US_RESULT(FUSVector) = *A; }
	US_NATIVE(SubtractEqual_VectorVector) { USP_GET_VECTOR_REF(A); USP_GET_VECTOR(B); USP_FINISH; *A = *A - B; US_RESULT(FUSVector) = *A; }
	US_NATIVE(VSize) { USP_GET_VECTOR(A); USP_FINISH; US_RESULT(float) = A.Size(); }
	US_NATIVE(Normal) { USP_GET_VECTOR(A); USP_FINISH; US_RESULT(FUSVector) = USRotation::Normal(A); }
	US_NATIVE(Invert)
	{
		USP_GET_VECTOR_REF(X); USP_GET_VECTOR_REF(Y); USP_GET_VECTOR_REF(Z); USP_FINISH;
		FMatrix M(X->ToFVector(), Y->ToFVector(), Z->ToFVector(), FVector::ZeroVector);
		const FMatrix I = M.Inverse();
		*X = FUSVector(I.GetScaledAxis(EAxis::X));
		*Y = FUSVector(I.GetScaledAxis(EAxis::Y));
		*Z = FUSVector(I.GetScaledAxis(EAxis::Z));
	}
	US_NATIVE(VRand) { USP_FINISH; US_RESULT(FUSVector) = FUSVector(FMath::VRand()); }
	US_NATIVE(MirrorVectorByNormal)
	{
		USP_GET_VECTOR(V); USP_GET_VECTOR(N); USP_FINISH;
		N = USRotation::Normal(N);
		const float D = V.X * N.X + V.Y * N.Y + V.Z * N.Z;
		US_RESULT(FUSVector) = V - N * (2.f * D);
	}

	// ---- rotator ----
	US_NATIVE(EqualEqual_RotatorRotator) { USP_GET_ROTATOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(uint32) = (A.Pitch == B.Pitch && A.Yaw == B.Yaw && A.Roll == B.Roll) ? 1u : 0u; }
	US_NATIVE(NotEqual_RotatorRotator) { USP_GET_ROTATOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(uint32) = (A.Pitch != B.Pitch || A.Yaw != B.Yaw || A.Roll != B.Roll) ? 1u : 0u; }
	US_NATIVE(Multiply_RotatorFloat) { USP_GET_ROTATOR(A); USP_GET_FLOAT(B); USP_FINISH; US_RESULT(FUSRotator) = FUSRotator(USToInt(A.Pitch * B), USToInt(A.Yaw * B), USToInt(A.Roll * B)); }
	US_NATIVE(Multiply_FloatRotator) { USP_GET_FLOAT(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(FUSRotator) = FUSRotator(USToInt(B.Pitch * A), USToInt(B.Yaw * A), USToInt(B.Roll * A)); }
	US_NATIVE(Divide_RotatorFloat)
	{
		USP_GET_ROTATOR(A); USP_GET_FLOAT(B); USP_FINISH;
		US_RESULT(FUSRotator) = FUSRotator(USToInt(A.Pitch / B), USToInt(A.Yaw / B), USToInt(A.Roll / B));
	}
	US_NATIVE(MultiplyEqual_RotatorFloat) { USP_GET_ROTATOR_REF(A); USP_GET_FLOAT(B); USP_FINISH; *A = FUSRotator(USToInt(A->Pitch * B), USToInt(A->Yaw * B), USToInt(A->Roll * B)); US_RESULT(FUSRotator) = *A; }
	US_NATIVE(DivideEqual_RotatorFloat)
	{
		USP_GET_ROTATOR_REF(A); USP_GET_FLOAT(B); USP_FINISH;
		*A = FUSRotator(USToInt(A->Pitch / B), USToInt(A->Yaw / B), USToInt(A->Roll / B));
		US_RESULT(FUSRotator) = *A;
	}
	US_NATIVE(Add_RotatorRotator) { USP_GET_ROTATOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(FUSRotator) = FUSRotator(A.Pitch + B.Pitch, A.Yaw + B.Yaw, A.Roll + B.Roll); }
	US_NATIVE(Subtract_RotatorRotator) { USP_GET_ROTATOR(A); USP_GET_ROTATOR(B); USP_FINISH; US_RESULT(FUSRotator) = FUSRotator(A.Pitch - B.Pitch, A.Yaw - B.Yaw, A.Roll - B.Roll); }
	US_NATIVE(AddEqual_RotatorRotator) { USP_GET_ROTATOR_REF(A); USP_GET_ROTATOR(B); USP_FINISH; *A = FUSRotator(A->Pitch + B.Pitch, A->Yaw + B.Yaw, A->Roll + B.Roll); US_RESULT(FUSRotator) = *A; }
	US_NATIVE(SubtractEqual_RotatorRotator) { USP_GET_ROTATOR_REF(A); USP_GET_ROTATOR(B); USP_FINISH; *A = FUSRotator(A->Pitch - B.Pitch, A->Yaw - B.Yaw, A->Roll - B.Roll); US_RESULT(FUSRotator) = *A; }
	US_NATIVE(GetAxes)
	{
		USP_GET_ROTATOR(A); USP_GET_VECTOR_REF(X); USP_GET_VECTOR_REF(Y); USP_GET_VECTOR_REF(Z); USP_FINISH;
		const USRotation::FAxes Axes = USRotation::GetAxes(A);
		*X = Axes.X;
		*Y = Axes.Y;
		*Z = Axes.Z;
	}
	US_NATIVE(GetUnAxes)
	{
		USP_GET_ROTATOR(A); USP_GET_VECTOR_REF(X); USP_GET_VECTOR_REF(Y); USP_GET_VECTOR_REF(Z); USP_FINISH;
		*X = TurnBack(FUSVector(1, 0, 0), A);
		*Y = TurnBack(FUSVector(0, 1, 0), A);
		*Z = TurnBack(FUSVector(0, 0, 1), A);
	}
	US_NATIVE(RotRand)
	{
		USP_GET_UBOOL_OPTX(bRoll, false); USP_FINISH;
		FUSRotator R(FMath::RandHelper(65536), FMath::RandHelper(65536), bRoll ? FMath::RandHelper(65536) : 0);
		US_RESULT(FUSRotator) = R;
	}
	US_NATIVE(OrthoRotation)
	{
		USP_GET_VECTOR(X); USP_GET_VECTOR(Y); USP_GET_VECTOR(Z); USP_FINISH;
		US_RESULT(FUSRotator) = USRotation::OfAxes({ X, Y, Z });
	}
	US_NATIVE(Normalize)
	{
		USP_GET_ROTATOR(R); USP_FINISH;
		auto N = [](int32 V) { V &= 0xFFFF; return V > 32767 ? V - 65536 : V; };
		US_RESULT(FUSRotator) = FUSRotator(N(R.Pitch), N(R.Yaw), N(R.Roll));
	}

	// ---- quaternions / curves ----
	US_NATIVE(QuatProduct) { USP_GET_STRUCT(FUSQuat, A); USP_GET_STRUCT(FUSQuat, B); USP_FINISH; US_RESULT(FUSQuat) = USRotation::Multiply(A, B); }
	US_NATIVE(QuatInvert) { USP_GET_STRUCT(FUSQuat, A); USP_FINISH; US_RESULT(FUSQuat) = FromFQuat(ToFQuat(A).Inverse()); }
	US_NATIVE(QuatRotateVector) { USP_GET_STRUCT(FUSQuat, A); USP_GET_VECTOR(B); USP_FINISH; US_RESULT(FUSVector) = Turn(B, A); }
	US_NATIVE(QuatFindBetween)
	{
		USP_GET_VECTOR(A); USP_GET_VECTOR(B); USP_FINISH;
		// (by the sine: two opposite directions are no turn)
		const FVector Cross = FVector::CrossProduct(A.ToFVector(), B.ToFVector());
		const double Sine = Cross.Size();
		const double Angle = FMath::Asin(FMath::Min(Sine, 1.0));
		const bool bBack = FVector::DotProduct(A.ToFVector(), B.ToFVector()) < 0.0;
		US_RESULT(FUSQuat) = FromFQuat(Sine > 1e-3 ? FQuat(Cross / Sine, bBack ? UE_DOUBLE_PI - Angle : Angle) : FQuat::Identity);
	}
	US_NATIVE(QuatFromAxisAndAngle) { USP_GET_VECTOR(Axis); USP_GET_FLOAT(Angle); USP_FINISH; US_RESULT(FUSQuat) = USRotation::About(Axis, Angle); }
	// A quaternion of UE2 stands for the turn back (measured): QuatRotateVector(QuatFromRotator(R), V) is V << R. So the turn that comes first is
	// on the right of a product of quaternions made from axes, and on the left of one of quaternions made from rotators.
	US_NATIVE(QuatFromRotator) { USP_GET_ROTATOR(A); USP_FINISH; US_RESULT(FUSQuat) = USRotation::ToQuat(A); }
	US_NATIVE(QuatToRotator) { USP_GET_STRUCT(FUSQuat, A); USP_FINISH; US_RESULT(FUSRotator) = USRotation::OfQuat(A); }
	US_NATIVE(QuatSlerp) { USP_GET_STRUCT(FUSQuat, A); USP_GET_STRUCT(FUSQuat, B); USP_GET_FLOAT(Alpha); USP_FINISH; US_RESULT(FUSQuat) = FromFQuat(FQuat::Slerp(ToFQuat(A), ToFQuat(B), Alpha)); }

	/** InterpCurve { array<InterpCurvePoint {InVal, OutVal}> Points; } */
	struct FCurveTemp
	{
		FUSScriptArray Points;
		~FCurveTemp() { if (Points.Data) { FMemory::Free(Points.Data); } }
		const float* Pt(int32 i) const { return reinterpret_cast<const float*>(Points.Data) + i * 2; }
	};
	US_NATIVE(InterpCurveEval)
	{
		alignas(16) uint8 Buf[64] = {};
		US_STEP_PARM(Buf);
		USP_GET_FLOAT(Input);
		USP_FINISH;
		FCurveTemp C;
		C.Points = *reinterpret_cast<FUSScriptArray*>(Buf);
		float Out = 0.f;
		if (C.Points.Num > 0)
		{
			if (Input <= C.Pt(0)[0]) { Out = C.Pt(0)[1]; }
			else if (Input >= C.Pt(C.Points.Num - 1)[0]) { Out = C.Pt(C.Points.Num - 1)[1]; }
			else
			{
				for (int32 i = 1; i < C.Points.Num; ++i)
				{
					if (Input < C.Pt(i)[0])
					{
						const float* P0 = C.Pt(i - 1);
						const float* P1 = C.Pt(i);
						const float D = P1[0] - P0[0];
						Out = D > 0.f ? P0[1] + (Input - P0[0]) / D * (P1[1] - P0[1]) : P0[1];
						break;
					}
				}
			}
		}
		US_RESULT(float) = Out;
	}
	static void CurveRange(FUSFrame& Stack, int32 Which)
	{
		alignas(16) uint8 Buf[64] = {};
		US_STEP_PARM(Buf);
		USP_GET_FLOAT_REF(Min);
		USP_GET_FLOAT_REF(Max);
		USP_FINISH;
		FCurveTemp C;
		C.Points = *reinterpret_cast<FUSScriptArray*>(Buf);
		*Min = 0.f;
		*Max = 0.f;
		for (int32 i = 0; i < C.Points.Num; ++i)
		{
			const float V = C.Pt(i)[Which];
			*Min = i == 0 ? V : FMath::Min(*Min, V);
			*Max = i == 0 ? V : FMath::Max(*Max, V);
		}
	}
	US_NATIVE(InterpCurveGetOutputRange) { CurveRange(Stack, 1); }
	US_NATIVE(InterpCurveGetInputDomain) { CurveRange(Stack, 0); }

	// ---- strings ----
	US_NATIVE(Concat_StrStr) { USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; US_RESULT(FString) = A + B; }
	US_NATIVE(At_StrStr) { USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; US_RESULT(FString) = A + TEXT(" ") + B; }
#define STR_CMP(Name, Expr) US_NATIVE(Name) { USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; const int32 C = FCString::Strcmp(*A, *B); US_RESULT(uint32) = (Expr) ? 1u : 0u; }
	STR_CMP(Less_StrStr, C < 0)
	STR_CMP(Greater_StrStr, C > 0)
	STR_CMP(LessEqual_StrStr, C <= 0)
	STR_CMP(GreaterEqual_StrStr, C >= 0)
	STR_CMP(EqualEqual_StrStr, C == 0)
	STR_CMP(NotEqual_StrStr, C != 0)
	US_NATIVE(ComplementEqual_StrStr) { USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; US_RESULT(uint32) = A.Equals(B, ESearchCase::IgnoreCase) ? 1u : 0u; }
	US_NATIVE(Len) { USP_GET_STR(S); USP_FINISH; US_RESULT(int32) = S.Len(); }
	US_NATIVE(InStr) { USP_GET_STR(S); USP_GET_STR(T); USP_FINISH; US_RESULT(int32) = T.IsEmpty() ? 0 : S.Find(T, ESearchCase::CaseSensitive); }
	US_NATIVE(Mid) { USP_GET_STR(S); USP_GET_INT(I); USP_GET_INT_OPTX(J, 65535); USP_FINISH; US_RESULT(FString) = UMid(S, I, J); }
	US_NATIVE(Left) { USP_GET_STR(S); USP_GET_INT(I); USP_FINISH; US_RESULT(FString) = ULeft(S, I); }
	US_NATIVE(Right) { USP_GET_STR(S); USP_GET_INT(I); USP_FINISH; US_RESULT(FString) = URight(S, I); }
	US_NATIVE(Caps) { USP_GET_STR(S); USP_FINISH; US_RESULT(FString) = S.ToUpper(); }
	US_NATIVE(Locs) { USP_GET_STR(S); USP_FINISH; US_RESULT(FString) = S.ToLower(); }
	US_NATIVE(Chr) { USP_GET_INT(I); USP_FINISH; FString S; if (I != 0) { S.AppendChar(TCHAR(I & 0xFFFF)); } US_RESULT(FString) = S; }
	US_NATIVE(Asc) { USP_GET_STR(S); USP_FINISH; US_RESULT(int32) = S.Len() ? int32(S[0]) : 0; }
	US_NATIVE(Divide)
	{
		USP_GET_STR(Src); USP_GET_STR(Div); USP_GET_STR_REF(L); USP_GET_STR_REF(R); USP_FINISH;
		const int32 I = Div.IsEmpty() ? INDEX_NONE : Src.Find(Div, ESearchCase::CaseSensitive);
		if (I == INDEX_NONE)
		{
			US_RESULT(uint32) = 0;
			return;
		}
		*L = Src.Left(I);
		*R = Src.Mid(I + Div.Len());
		US_RESULT(uint32) = 1;
	}
	US_NATIVE(Split)
	{
		USP_GET_STR(Src); USP_GET_STR(Div); USP_GET_ARRAY_REF(Parts, PartsProp); USP_FINISH;
		// Reading an out array evaluates its current value into a deep copy.
		// Release that copy as well as the old contents of the actual destination.
		if (!PartsProp || PartsProp->Type != EUSType::Array || !PartsProp->Inner || PartsProp->Inner->Type != EUSType::Str)
		{
			US_RESULT(int32) = 0;
			return;
		}
		PartsProp->DestroySingle(&PartsTemp);
		TArray<FString> Out;
		if (!Div.IsEmpty())
		{
			int32 Start = 0;
			while (Start < Src.Len())
			{
				const int32 I = Src.Find(Div, ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
				if (I == INDEX_NONE) break;
				Out.Add(Src.Mid(Start, I - Start));
				Start = I + Div.Len();
			}
			Out.Add(Src.Mid(Start));
		}
		else
		{
			Out.Add(Src);
		}
		SetStringArray(Parts, PartsProp, Out);
		US_RESULT(int32) = Out.Num();
	}
	US_NATIVE(Repl)
	{
		USP_GET_STR(Src); USP_GET_STR(Match); USP_GET_STR(With); USP_GET_UBOOL_OPTX(bCase, false); USP_FINISH;
		US_RESULT(FString) = Match.IsEmpty() ? Src : Src.Replace(*Match, *With, bCase ? ESearchCase::CaseSensitive : ESearchCase::IgnoreCase);
	}
	US_NATIVE(StrCmp)
	{
		USP_GET_STR(S); USP_GET_STR(T); USP_GET_INT_OPTX(Count, INDEX_NONE); USP_GET_UBOOL_OPTX(bCase, false); USP_FINISH;
		int32 R;
		if (Count >= 0)
		{
			R = bCase ? FCString::Strncmp(*S, *T, Count) : FCString::Strnicmp(*S, *T, Count);
		}
		else
		{
			R = bCase ? FCString::Strcmp(*S, *T) : FCString::Stricmp(*S, *T);
		}
		US_RESULT(int32) = R;
	}
	US_NATIVE(Eval) { USP_GET_UBOOL(C); USP_GET_STR(A); USP_GET_STR(B); USP_FINISH; US_RESULT(FString) = C ? A : B; }
	US_NATIVE(SubtractEqual_StrStr) { USP_GET_STR_REF(A); USP_GET_STR(B); USP_FINISH; if (!B.IsEmpty()) { *A = A->Replace(*B, TEXT(""), ESearchCase::CaseSensitive); } US_RESULT(FString) = *A; }
	US_NATIVE(AtEqual_StrStr) { USP_GET_STR_REF(A); USP_GET_STR(B); USP_FINISH; *A = *A + TEXT(" ") + B; US_RESULT(FString) = *A; }
	US_NATIVE(ConcatEqual_StrStr) { USP_GET_STR_REF(A); USP_GET_STR(B); USP_FINISH; *A += B; US_RESULT(FString) = *A; }

	// ---- objects / names ----
	US_NATIVE(EqualEqual_ObjectObject) { USP_GET_OBJECT(A); USP_GET_OBJECT(B); USP_FINISH; US_RESULT(uint32) = Live(A) == Live(B) ? 1u : 0u; }
	US_NATIVE(NotEqual_ObjectObject) { USP_GET_OBJECT(A); USP_GET_OBJECT(B); USP_FINISH; US_RESULT(uint32) = Live(A) != Live(B) ? 1u : 0u; }
	US_NATIVE(EqualEqual_NameName) { USP_GET_NAME(A); USP_GET_NAME(B); USP_FINISH; US_RESULT(uint32) = A == B ? 1u : 0u; }
	US_NATIVE(NotEqual_NameName) { USP_GET_NAME(A); USP_GET_NAME(B); USP_FINISH; US_RESULT(uint32) = A != B ? 1u : 0u; }

	US_NATIVE(Log)
	{
		USP_GET_STR(S); USP_GET_NAME_OPTX(Tag, NAME_None); USP_FINISH;
		UE_LOG(LogUScript, Log, TEXT("%s: %s"), Tag == NAME_None ? TEXT("ScriptLog") : *Tag.ToString(), *S);
	}
	US_NATIVE(Warn)
	{
		USP_GET_STR(S); USP_FINISH;
		FUSWorld& World = Stack.Object && Stack.Object->World ? *Stack.Object->World : FUSWorld::Transient();
		World.LogScriptWarning(Stack.Describe() + TEXT(" ") + S);
	}
	US_NATIVE(Localize)
	{
		USP_GET_STR(Section); USP_GET_STR(Key); USP_GET_STR(Package); USP_FINISH;
		FString V;
		if (!FUSRuntime::Get().GetLocalized(Package, Section, Key, V))
		{
			V = FString::Printf(TEXT("<?int?%s.%s.%s?>"), *Package, *Section, *Key);
		}
		US_RESULT(FString) = V;
	}

	// ---- states ----
	US_NATIVE(GotoState)
	{
		USP_GET_NAME_OPTX(S, NAME_None); USP_GET_NAME_OPTX(L, NAME_None); USP_FINISH;
		if (!Self || !Self->StateFrame)
		{
			return;
		}
		const FName Current = Self->StateFrame->StateNode ? Self->StateFrame->StateNode->Name : NAME_None;
		if (S != Current || S == NAME_None)
		{
			if (!USVM::GotoState(Self, S, L) && S != NAME_None && S != FName(TEXT("Auto")))
			{
				USVM::ScriptWarn(&Stack, FString::Printf(TEXT("GotoState (%s %s): state not found"), *S.ToString(), *L.ToString()));
			}
		}
		else
		{
			USGotoLabel(Self, L == NAME_None ? FName(TEXT("Begin")) : L);
		}
	}
	US_NATIVE(IsInState)
	{
		USP_GET_NAME(N); USP_FINISH;
		bool bIn = false;
		if (Self && Self->StateFrame)
		{
			int32 Guard = 0;
			for (FUSStruct* S = Self->StateFrame->StateNode; S && Guard < 64; S = S->GetSuperStruct(), ++Guard)
			{
				if (S->Name == N)
				{
					bIn = true;
					break;
				}
			}
		}
		US_RESULT(uint32) = bIn ? 1u : 0u;
	}
	US_NATIVE(GetStateName)
	{
		USP_FINISH;
		US_RESULT(FName) = (Self && Self->StateFrame && Self->StateFrame->StateNode) ? Self->StateFrame->StateNode->Name : NAME_None;
	}
	US_NATIVE(Enable)
	{
		USP_GET_NAME(N); USP_FINISH;
		if (Self && Self->StateFrame)
		{
			Self->StateFrame->Disabled &= ~USVM::GetProbe(N);
		}
	}
	US_NATIVE(Disable)
	{
		USP_GET_NAME(N); USP_FINISH;
		if (Self && Self->StateFrame)
		{
			Self->StateFrame->Disabled |= USVM::GetProbe(N);
		}
	}

	// ---- classes / reflection ----
	US_NATIVE(ClassIsChildOf)
	{
		USP_GET_OBJECT(A); USP_GET_OBJECT(B); USP_FINISH;
		const bool bClassA = A && (A->Flags & USF_Field) && A->Class && A->Class->Name == TEXT("Class");
		const bool bClassB = B && (B->Flags & USF_Field) && B->Class && B->Class->Name == TEXT("Class");
		US_RESULT(uint32) = (bClassA && bClassB && static_cast<FUSClass*>(A)->IsChildOf(static_cast<FUSClass*>(B))) ? 1u : 0u;
	}
	US_NATIVE(IsA)
	{
		USP_GET_NAME(N); USP_FINISH;
		const bool bIsA = Self && Self->IsA(N);
		US_RESULT(uint32) = bIsA ? 1u : 0u;
	}
	US_NATIVE(GetPropertyText)
	{
		USP_GET_STR(Name); USP_FINISH;
		FString Out;
		if (FUSProperty* P = Self ? Self->FindProperty(FName(*Name)) : nullptr; P && (P->ObjectFlags & USFlags::RF_Public))
		{
			// Match an instance-variable read. Identity alone never needs the asset.
			if (!Self->Data && (Self->Flags & USF_Placeholder) && !Self->IdentityField(P))
			{
				FUSRuntime::Get().MaterializePlaceholder(Self);
			}
			if (Self->World && Self == Self->World->GetInputDevice() && P->Type == EUSType::Str)
			{
				Self->World->RefreshInputBindings();
			}
			if (Self->Data)
			{
				for (int32 I = 0; I < P->ArrayDim; ++I)
				{
					if (I) Out += TEXT(",");
					P->ExportText(Out, Self->Data + P->Offset + I * P->ElementSize, true);
				}
			}
			else if (const void* Field = Self->IdentityField(P))
			{
				P->ExportText(Out, Field, true);
			}
		}
		US_RESULT(FString) = Out;
	}
	static FUSObject* FindLiveObject(FUSWorld* World, const FString& Path, FUSClass* Class);

	US_NATIVE(SetPropertyText)
	{
		USP_GET_STR(Name); USP_GET_STR(Value); USP_FINISH;
		bool bOk = false;
		if (FUSProperty* P = Self ? Self->FindProperty(FName(*Name)) : nullptr;
			P && (P->ObjectFlags & USFlags::RF_Public) && !(P->PropertyFlags & USFlags::CPF_Const))
		{
			if (Self->Data)
			{
				const TCHAR* In = *Value;
				bOk = P->ImportText(In, Self->Data + P->Offset);
				// UE2's SetPropertyText resolves an object reference against every live object, not only
				// serialized package exports. ImportText only finds exports, so fall back to a live-object
				// lookup when the reference names a runtime object (e.g. the local Engine.Viewport). As in
				// retail there is no class filter: the named object binds and the script is trusted for the
				// type. Reading a field that lies outside the bound object's own class layout yields zero
				// (execInstanceVariable's bounds check), so a mod's Player-overlay proxy reads the real
				// object where the layouts coincide and reads zero beyond it.
				if (bOk && P->Type == EUSType::Object && !*reinterpret_cast<FUSObject**>(Self->Data + P->Offset))
				{
					FString Ref = Value.TrimStartAndEnd();
					int32 Quote;
					if (Ref.FindChar(TEXT('\''), Quote))
					{
						Ref = Ref.Mid(Quote + 1).Replace(TEXT("'"), TEXT(""));
					}
					if (!Ref.IsEmpty() && !Ref.Equals(TEXT("None"), ESearchCase::IgnoreCase))
					{
						const FString Path = FUSRuntime::Get().ResolveObjectName(Ref);
						if (FUSObject* Live = FindLiveObject(&FUSWorld::ForCall(Self, Stack), Path, nullptr))
						{
							*reinterpret_cast<FUSObject**>(Self->Data + P->Offset) = Live;
						}
					}
				}
			}
		}
		US_RESULT(uint32) = bOk ? 1u : 0u;
	}
	US_NATIVE(GetEnum)
	{
		USP_GET_OBJECT(E); USP_GET_INT(I); USP_FINISH;
		FName N = NAME_None;
		if (E && (E->Flags & USF_Field) && E->Class && E->Class->Name == TEXT("Enum"))
		{
			const FUSEnum* En = static_cast<FUSEnum*>(E);
			if (En->Names.IsValidIndex(I))
			{
				N = En->Names[I];
			}
		}
		US_RESULT(FName) = N;
	}
	static FUSObject* LoadObjectByName(const FString& Name, FUSObject* ClassObj)
	{
		FUSRuntime& RT = FUSRuntime::Get();
		if (!ClassObj || !(ClassObj->Flags & USF_Field) || !ClassObj->Class || ClassObj->Class->Name != TEXT("Class")) return nullptr;
		const FString Path = RT.ResolveObjectName(Name);
		FString Package, Relative;
		if (!Path.Split(TEXT("."), &Package, &Relative) || Package.IsEmpty() || Relative.IsEmpty() || Path.Contains(TEXT("%"))) return nullptr;
		FUSClass* C = static_cast<FUSClass*>(ClassObj);
		if (C->Name == TEXT("Class") && (C->Flags & USF_Intrinsic))
		{
			return RT.FindClass(Path);
		}
		FUSObject* O = nullptr;
		if (FUSLinker* L = RT.LoadPackage(FName(*Package)))
		{
			int32 Dot = INDEX_NONE;
			Relative.FindLastChar(TEXT('.'), Dot);
			const FName Leaf(*Relative.Mid(Dot + 1), FNAME_Find);
			const int32 Ei = L->FindDynamicExport(Leaf, C);
			if (Ei != INDEX_NONE) O = L->GetExport(Ei, true);
			else if (Dot == INDEX_NONE) O = L->FindNativeClass(Leaf);
			if (!O) O = RT.FindObject(Path, C);
		}
		if (!O && RT.ContentObjectExists && RT.ContentObjectExists(Path, C->GetName()))
		{
			O = RT.GetPlaceholder(Path, C);
		}
		// A requested type never changes the type of an existing package group or asset.
		return O && O->IsA(C) ? O : nullptr;
	}
	US_NATIVE(DynamicLoadObject)
	{
		USP_GET_STR(Name); USP_GET_OBJECT(ClassObj); USP_GET_UBOOL_OPTX(bMayFail, false); USP_FINISH;
		FUSObject* O = LoadObjectByName(Name, ClassObj);
		if (!O && !bMayFail)
		{
			USVM::ScriptWarn(&Stack, FString::Printf(TEXT("DynamicLoadObject: cannot load %s"), *Name));
		}
		US_RESULT(FUSObject*) = O;
	}
	// UE2's object iterator includes class metadata. This runtime has one shared metadata pool
	// and separate instance pools for each script world. Never expose instances from another match.
	static bool VisibleObject(FUSObject* O)
	{
		// Default__ objects are our storage for UStruct defaults. UE2 does not enumerate them.
		return O && !(O->Flags & (USF_ClassDefault | USF_PendingKill | USF_LoadFailed));
	}

	// UE2's AllObjects and GetReferencers walk one object table. Merge the world's
	// instances with shared metadata in registration order. Both arrays can grow
	// during a script call, so keep indices instead of pointers into their storage.
	struct FObjectCursor
	{
		const TArray<FUSObject*>& Objects;
		const TArray<FUSObject*>& Metadata = FUSRuntime::Get().GetMetadata();
		int32 ObjIndex = 0;
		int32 MetaIndex = 0;

		explicit FObjectCursor(FUSWorld& World) : Objects(World.GetObjects()) {}

		FUSObject* Next()
		{
			while (ObjIndex < Objects.Num() || MetaIndex < Metadata.Num())
			{
				const bool bWorld = MetaIndex == Metadata.Num()
					|| (ObjIndex < Objects.Num() && MetaIndex >= Objects[ObjIndex]->MetadataAtCreation);
				FUSObject* O = bWorld ? Objects[ObjIndex++] : Metadata[MetaIndex++];
				++USVM::GStatObjectVisits;
				if (VisibleObject(O)) return O;
			}
			return nullptr;
		}
	};

	static FUSObject* FindLiveObject(FUSWorld* World, const FString& Path, FUSClass* Class)
	{
		if (Path.IsEmpty())
		{
			return nullptr;
		}
		int32 Dot = INDEX_NONE;
		Path.FindLastChar(TEXT('.'), Dot);
		const FName Name(*Path.Mid(Dot + 1), FNAME_Find);
		if (Name.IsNone())
		{
			return nullptr;
		}
		for (const TArray<FUSObject*>* Pool : { &World->GetObjects(), &FUSRuntime::Get().GetMetadata() })
		{
			// IsA may finish loading a class, adding more fields to the metadata pool.
			const int32 Count = Pool->Num();
			for (int32 I = 0; I < Count; ++I)
			{
				FUSObject* O = (*Pool)[I];
				if (VisibleObject(O) && O->Name == Name && O->GetPathName().Equals(Path, ESearchCase::IgnoreCase)
					&& (!Class || O->IsA(Class)))
				{
					// FindObject resolves a named path. A NAME_Transient display string isn't a
					// unique path component, even if the final child has an explicit name.
					const FUSObject* Part = O;
					for (int32 Depth = 0; Part && Depth <= 64 && !(Part->Flags & USF_TransientName); ++Depth)
					{
						Part = Part->Outer;
					}
					if (!Part) return O;
				}
			}
		}
		return nullptr;
	}

	US_NATIVE(FindObject)
	{
		USP_GET_STR(Name); USP_GET_OBJECT(ClassObj); USP_FINISH;
		FUSClass* C = ClassObj && (ClassObj->Flags & USF_Field) && ClassObj->Class && ClassObj->Class->Name == TEXT("Class")
			? static_cast<FUSClass*>(ClassObj) : nullptr;
		const FString Path = FUSRuntime::Get().ResolveObjectName(Name);
		FUSObject* Found = ClassObj && !C ? nullptr : FindLiveObject(&FUSWorld::ForCall(Self, Stack), Path, C);
		US_RESULT(FUSObject*) = Found;
	}

	// ---- config (never written: the player's install is read only) ----
	US_NATIVE(NoOp) { USP_FINISH; }
	/** Object.SaveConfig: this object's config values into our own per-user ini (FUSRuntime::SaveConfig). */
	US_NATIVE(SaveConfig)
	{
		USP_FINISH;
		if (Self && Self->Class && Self->Data)
		{
			FUSRuntime::Get().SaveConfig(Self->Class, Self->Data);
		}
	}
	/** Object.StaticSaveConfig: the class defaults' config values. */
	US_NATIVE(StaticSaveConfig)
	{
		USP_FINISH;
		FUSClass* C = Self && (Self->Flags & USF_Field) ? static_cast<FUSClass*>(Self) : (Self ? Self->Class : nullptr);
		if (C && C->Defaults.Num() >= C->PropertiesSize)
		{
			FUSRuntime::Get().SaveConfig(C, C->Defaults.GetData());
		}
	}
	/** Object.ResetConfig, StaticClearConfig (static) and ClearConfig: what was saved is forgotten (FUSRuntime::ResetConfig). */
	US_NATIVE(ResetConfig)
	{
		USP_GET_STR_OPTX(PropName, FString());
		USP_FINISH;
		if (FUSClass* C = Self && (Self->Flags & USF_Field) ? static_cast<FUSClass*>(Self) : (Self ? Self->Class : nullptr))
		{
			FUSRuntime::Get().ResetConfig(C, PropName);
		}
	}
	US_NATIVE(StopWatch) { USP_GET_UBOOL_OPTX(B, false); USP_FINISH; }
	US_NATIVE(ReturnFalse) { USP_FINISH; US_RESULT(uint32) = 0; }
	US_NATIVE(PlatformIs64Bit) { USP_FINISH; US_RESULT(uint32) = 1u; } // UE is 64-bit only (PLATFORM_64BITS is deprecated)
	US_NATIVE(PlatformIsWindows) { USP_FINISH; US_RESULT(uint32) = PLATFORM_WINDOWS ? 1u : 0u; }
	US_NATIVE(PlatformIsUnix) { USP_FINISH; US_RESULT(uint32) = (PLATFORM_LINUX || PLATFORM_MAC) ? 1u : 0u; }
	US_NATIVE(PlatformIsMacOS) { USP_FINISH; US_RESULT(uint32) = PLATFORM_MAC ? 1u : 0u; }
	US_NATIVE(GetPerObjectNames)
	{
		USP_GET_STR(Ini); USP_GET_STR_OPTX(Cls, FString()); USP_GET_INT_OPTX(Max, 1024); USP_FINISH;
		// empty array result (zeroed by the caller)
	}
	static bool ObjectReferences(FUSObject* O, const FUSObject* Target)
	{
		// UE2's reference archive enters UObject::Serialize on every source,
		// including objects with no matching references. Record the walk once.
		if (!(O->ObjectFlags & USFlags::RF_DebugSerialize))
		{
			O->ObjectFlags |= USFlags::RF_DebugSerialize;
			O->InitIdentityFields();
		}
		if (O->Class == Target || O->Outer == Target || O->Linker == Target || (O->StateFrame && (O->StateFrame->StateNode == Target
			|| O->StateFrame->CodeNode == Target || O->StateFrame->LatentObject == Target)))
		{
			return true;
		}
		const FUSClass* Layout = O->Class;
		const uint8* Data = O->Data;
		if (O->Flags & USF_Linker)
		{
			return static_cast<const FUSLinker*>(O)->ReferencesObject(Target);
		}
		if (O->World)
		{
			bool bReferenced = false;
			O->World->VisitNativeReferences(O, [&](FUSObject* Item) { bReferenced |= Item == Target; });
			if (bReferenced) return true;
		}
		if (O->Flags & USF_Field)
		{
			const auto* Field = static_cast<const FUSField*>(O);
			if (Field->SuperField == Target || Field->Next == Target) return true;
			if (Field->IsA(TEXT("Property")))
			{
				const auto* P = static_cast<const FUSProperty*>(Field);
				return P->Enum == Target || P->PropertyClass == Target || P->MetaClass == Target || P->Struct == Target
					|| P->Inner == Target || P->DelegateFunction == Target;
			}
			if (Field->IsA(TEXT("Struct")))
			{
				const auto* S = static_cast<const FUSStruct*>(Field);
				if (S->Children == Target || (S->Linker && S->Linker->ScriptReferences(S, Target))) return true;
				if (Layout->Name == TEXT("Function"))
				{
					const auto* Fn = static_cast<const FUSFunction*>(S);
					if ((Fn->FunctionFlags & USFlags::FUNC_Native) && Fn->Parms.Contains(Target)) return true;
				}
			}
			if (Layout && Layout->Name == TEXT("Class"))
			{
				Layout = static_cast<const FUSClass*>(O);
				if (Layout->ClassWithin == Target || Layout->Dependencies.Contains(Target)) return true;
				Data = Layout->Defaults.Num() >= Layout->PropertiesSize ? Layout->Defaults.GetData() : nullptr;
			}
		}
		if (Data && Layout)
		{
			for (FUSProperty* P : Layout->RefProps)
			{
				bool bFound = false;
				P->VisitReferences(Data + P->Offset, [&](FUSObject* Item) { bFound |= Item == Target; });
				if (bFound) return true;
			}
		}
		return false;
	}

	US_NATIVE(GetReferencers)
	{
		USP_GET_OBJECT(Target); USP_GET_ARRAY_REF(Refs, RefsProp); USP_FINISH;
		if (!RefsProp || RefsProp->Type != EUSType::Array || !RefsProp->Inner || RefsProp->Inner->Type != EUSType::Object)
		{
			return;
		}
		RefsProp->DestroySingle(&RefsTemp);
		RefsProp->DestroySingle(Refs);
		if (!Target)
		{
			return;
		}
		TArray<FUSObject*> Found;
		FObjectCursor Cursor(FUSWorld::ForCall(Self, Stack));
		while (FUSObject* O = Cursor.Next())
		{
			if (ObjectReferences(O, Target))
			{
				Found.Add(O);
			}
		}
		if (Found.Num())
		{
			const SIZE_T Bytes = sizeof(FUSObject*) * Found.Num();
			Refs->Data = static_cast<uint8*>(FMemory::Malloc(Bytes, 16));
			FMemory::Memcpy(Refs->Data, Found.GetData(), Bytes);
			Refs->Num = Refs->Max = Found.Num();
		}
	}
	US_NATIVE(AllPackageFiles)
	{
		USP_GET_STR_REF(FileName); USP_GET_STR(FileExt); USP_GET_STR(Prefix); USP_FINISH;
		const TArray<FString> Files = FUSRuntime::Get().GetPackageNames(FileExt, Prefix);
		int32 Index = 0;
		USRunIterator(Stack, [&]() -> bool
		{
			if (Files.IsValidIndex(Index))
			{
				*FileName = Files[Index++];
				return true;
			}
			FileName->Reset();
			return false;
		});
	}
	US_NATIVE(AllObjects)
	{
		USP_GET_OBJECT(BaseClass); USP_GET_OBJECT_REF(Out); USP_FINISH;
		FUSClass* C = static_cast<FUSClass*>(BaseClass);
		FObjectCursor Cursor(FUSWorld::ForCall(Self, Stack));
		USRunIterator(Stack, [&]() -> bool
		{
			while (FUSObject* O = Cursor.Next())
			{
				if (!C || O->IsA(C))
				{
					*Out = O;
					return true;
				}
			}
			// Retail clears the output on exhaustion. In early 3374 previews AllObjects
			// only writes on a match, even when no object matched at all.
			if (!FUSRuntime::Get().PreservesAllObjectsOutput())
			{
				*Out = nullptr;
			}
			return false;
		});
	}
}

void USNatives::RegisterCore()
{
	using namespace USCoreNatives;
#define N(Fn) { TEXT("Object"), TEXT(#Fn), &Fn }
	static const FUSNativeEntry Entries[] = {
		N(DivideEqual_FloatFloat), N(MultiplyEqual_FloatFloat), N(AddEqual_FloatFloat), N(SubtractEqual_FloatFloat),
		N(NotEqual_FloatFloat), N(ComplementEqual_FloatFloat), N(EqualEqual_FloatFloat), N(GreaterEqual_FloatFloat),
		N(LessEqual_FloatFloat), N(Greater_FloatFloat), N(Less_FloatFloat), N(Subtract_FloatFloat), N(Add_FloatFloat),
		N(Multiply_FloatFloat), N(Divide_FloatFloat), N(Percent_FloatFloat), N(MultiplyMultiply_FloatFloat), N(FMin), N(FMax),
		N(Abs), N(Sin), N(Asin), N(Cos), N(Acos), N(Tan), N(Atan), N(Exp), N(Loge), N(Sqrt), N(Square), N(Subtract_PreFloat),
		N(Ceil), N(Round), N(RoundWithFractionalCarry), N(FRand), N(RandRange), N(FClamp), N(Lerp), N(Smerp),
		N(Or_IntInt), N(Xor_IntInt), N(And_IntInt), N(GreaterGreaterGreater_IntInt), N(GreaterGreater_IntInt), N(LessLess_IntInt),
		N(Subtract_IntInt), N(Add_IntInt), N(Multiply_IntInt), N(Min), N(Max), N(NotEqual_IntInt), N(EqualEqual_IntInt),
		N(GreaterEqual_IntInt), N(LessEqual_IntInt), N(Greater_IntInt), N(Less_IntInt), N(Divide_IntInt), N(Clamp), N(Rand),
		N(SubtractSubtract_Int), N(AddAdd_Int), N(SubtractSubtract_PreInt), N(AddAdd_PreInt), N(SubtractEqual_IntInt),
		N(AddEqual_IntInt), N(DivideEqual_IntFloat), N(MultiplyEqual_IntFloat), N(Subtract_PreInt), N(Complement_PreInt),
		N(ClockwiseFrom_IntInt),
		N(SubtractSubtract_Byte), N(AddAdd_Byte), N(SubtractSubtract_PreByte), N(AddAdd_PreByte), N(SubtractEqual_ByteByte),
		N(AddEqual_ByteByte), N(DivideEqual_ByteByte), N(MultiplyEqual_ByteByte),
		N(OrOr_BoolBool), N(AndAnd_BoolBool), N(XorXor_BoolBool), N(NotEqual_BoolBool), N(EqualEqual_BoolBool), N(Not_PreBool),
		N(Subtract_PreVector), N(Multiply_VectorFloat), N(Multiply_FloatVector), N(Multiply_VectorVector), N(Divide_VectorFloat),
		N(Add_VectorVector), N(Subtract_VectorVector), N(LessLess_VectorRotator), N(GreaterGreater_VectorRotator),
		N(EqualEqual_VectorVector), N(NotEqual_VectorVector), N(Dot_VectorVector), N(Cross_VectorVector),
		N(MultiplyEqual_VectorFloat), N(MultiplyEqual_VectorVector), N(DivideEqual_VectorFloat), N(AddEqual_VectorVector),
		N(SubtractEqual_VectorVector), N(VSize), N(Normal), N(Invert), N(VRand), N(MirrorVectorByNormal),
		N(EqualEqual_RotatorRotator), N(NotEqual_RotatorRotator), N(Multiply_RotatorFloat), N(Multiply_FloatRotator),
		N(Divide_RotatorFloat), N(MultiplyEqual_RotatorFloat), N(DivideEqual_RotatorFloat), N(Add_RotatorRotator),
		N(Subtract_RotatorRotator), N(AddEqual_RotatorRotator), N(SubtractEqual_RotatorRotator), N(GetAxes), N(GetUnAxes),
		N(RotRand), N(OrthoRotation), N(Normalize),
		N(QuatProduct), N(QuatInvert), N(QuatRotateVector), N(QuatFindBetween), N(QuatFromAxisAndAngle), N(QuatFromRotator),
		N(QuatToRotator), N(QuatSlerp), N(InterpCurveEval), N(InterpCurveGetOutputRange), N(InterpCurveGetInputDomain),
		N(Concat_StrStr), N(At_StrStr), N(Less_StrStr), N(Greater_StrStr), N(LessEqual_StrStr), N(GreaterEqual_StrStr),
		N(EqualEqual_StrStr), N(NotEqual_StrStr), N(ComplementEqual_StrStr), N(Len), N(InStr), N(Mid), N(Left), N(Right),
		N(Caps), N(Locs), N(Chr), N(Asc), N(Divide), N(Split), N(Repl), N(StrCmp), N(Eval), N(SubtractEqual_StrStr),
		N(AtEqual_StrStr), N(ConcatEqual_StrStr),
		N(EqualEqual_ObjectObject), N(NotEqual_ObjectObject), N(EqualEqual_NameName), N(NotEqual_NameName),
		N(Log), N(Warn), N(Localize), N(GotoState), N(IsInState), N(GetStateName), N(Enable), N(Disable),
		N(ClassIsChildOf), N(IsA), N(GetPropertyText), N(SetPropertyText), N(GetEnum), N(DynamicLoadObject), N(FindObject),
		N(StopWatch), N(PlatformIs64Bit), N(PlatformIsWindows), N(PlatformIsUnix), N(PlatformIsMacOS), N(GetPerObjectNames),
		N(GetReferencers), N(AllObjects), N(AllPackageFiles),
		{ TEXT("Object"), TEXT("SaveConfig"), &SaveConfig }, { TEXT("Object"), TEXT("StaticSaveConfig"), &StaticSaveConfig },
		{ TEXT("Object"), TEXT("ResetConfig"), &ResetConfig }, { TEXT("Object"), TEXT("ClearConfig"), &ResetConfig },
		{ TEXT("Object"), TEXT("StaticClearConfig"), &ResetConfig }, { TEXT("Object"), TEXT("IsOnConsole"), &ReturnFalse },
		{ TEXT("Object"), TEXT("IsSoaking"), &ReturnFalse },
	};
#undef N
	Register(Entries, UE_ARRAY_COUNT(Entries));
}
#endif // OPENUT2K4_USCRIPT_ENABLED
