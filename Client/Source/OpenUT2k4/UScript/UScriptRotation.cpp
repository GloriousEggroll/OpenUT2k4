#include "UScriptRotation.h"

#if OPENUT2K4_USCRIPT_ENABLED

namespace
{
	/** Of an angle in units. (Not brought into one circle first: the further out it is, the less exact it gets, as in the original.) */
	void SinCos(int32 Units, float& OutSin, float& OutCos)
	{
		const float Angle = float(Units) * UE_PI / 32768.f;
		OutSin = float(FMath::Sin(double(Angle)));
		OutCos = float(FMath::Cos(double(Angle)));
	}

	int32 ToUnits(float Y, float X, double UnitsPerRadian)
	{
		return USToInt(float(FMath::TruncToDouble(double(float(FMath::Atan2(double(Y), double(X)))) * UnitsPerRadian)));
	}

	float Dot(const FUSVector& A, const FUSVector& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }

	float Flat(const FUSVector& V) { return FMath::Sqrt(V.X * V.X + V.Y * V.Y); }
}

USRotation::FAxes USRotation::GetAxes(const FUSRotator& R)
{
	float SP, CP, SY, CY, SR, CR;
	SinCos(R.Pitch, SP, CP);
	SinCos(R.Yaw, SY, CY);
	SinCos(R.Roll, SR, CR);
	// (the 0 added turns a -0 into a 0, which tells a half turn to the right from one to the left)
	FAxes A;
	A.X = FUSVector(CP * CY + 0.f, CP * SY + 0.f, SP + 0.f);
	A.Y = FUSVector(SR * SP * CY - CR * SY + 0.f, SR * SP * SY + CR * CY + 0.f, -SR * CP + 0.f);
	A.Z = FUSVector(-(CR * SP * CY + SR * SY) + 0.f, CY * SR - CR * SP * SY + 0.f, CR * CP + 0.f);
	return A;
}

FUSVector USRotation::Turn(const FUSVector& V, const FUSRotator& R)
{
	const FAxes A = GetAxes(R);
	return A.X * V.X + A.Y * V.Y + A.Z * V.Z;
}

FUSVector USRotation::TurnBack(const FUSVector& V, const FUSRotator& R)
{
	const FAxes A = GetAxes(R);
	return FUSVector(Dot(A.X, V), Dot(A.Y, V), Dot(A.Z, V));
}

FUSRotator USRotation::OfDirection(const FUSVector& V)
{
	constexpr double Scale = 65535.0 / (2.0 * UE_DOUBLE_PI);
	return FUSRotator(ToUnits(V.Z, Flat(V), Scale) & 0xFFFF, ToUnits(V.Y, V.X, Scale) & 0xFFFF, 0);
}

FUSRotator USRotation::OfAxes(const FAxes& Axes)
{
	constexpr double Scale = 32768.0 / UE_DOUBLE_PI;
	const int32 Pitch = ToUnits(Axes.X.Z, Flat(Axes.X), Scale), Yaw = ToUnits(Axes.X.Y, Axes.X.X, Scale);
	// how far Y and Z are turned against a rotation without roll
	const FUSVector Level = GetAxes(FUSRotator(Pitch, Yaw, 0)).Y;
	const int32 Roll = ToUnits(Dot(Axes.Z, Level), Dot(Axes.Y, Level), Scale);
	return FUSRotator(Pitch & 0xFFFF, Yaw & 0xFFFF, Roll & 0xFFFF);
}

FUSVector USRotation::Normal(const FUSVector& V)
{
	const float Square = V.SizeSquared();
	return Square < 1e-8f ? FUSVector() : V * (1.f / FMath::Sqrt(Square));
}

FUSQuat USRotation::ToQuat(const FUSRotator& R)
{
	const FAxes A = GetAxes(R);
	FUSQuat Q;
	const float Trace = A.X.X + A.Y.Y + A.Z.Z + 1.f;
	if (Trace > 0.f)
	{
		// (used however near it is to 0: close to a half turn the result isn't of length 1, which the original's scripts get as well)
		const float Root = FMath::Sqrt(Trace), Share = 0.5f / Root;
		Q.X = -((A.Y.Z - A.Z.Y) * Share);
		Q.Y = -((A.Z.X - A.X.Z) * Share);
		Q.Z = -((A.X.Y - A.Y.X) * Share);
		Q.W = Root * 0.5f;
		return Q;
	}
	// A half turn: by the axis that is turned least.
	const float M[3][3] = { { A.X.X, A.X.Y, A.X.Z }, { A.Y.X, A.Y.Y, A.Y.Z }, { A.Z.X, A.Z.Y, A.Z.Z } };
	const int32 I = M[0][0] > M[1][1] && M[0][0] > M[2][2] ? 0 : M[1][1] > M[2][2] ? 1 : 2;
	const int32 J = (I + 1) % 3, K = (I + 2) % 3;
	const float Root = FMath::Sqrt(M[I][I] - (M[J][J] + M[K][K]) + 1.f), Share = 0.5f / Root;
	float V[3];
	V[I] = Root * 0.5f;
	V[J] = (M[I][J] + M[J][I]) * Share;
	V[K] = (M[I][K] + M[K][I]) * Share;
	Q.X = V[0];
	Q.Y = V[1];
	Q.Z = V[2];
	Q.W = (M[J][K] + M[K][J]) * Share; // (the original adds, where the difference would be right)
	return Q;
}

FUSRotator USRotation::OfQuat(const FUSQuat& Q)
{
	const float X = -Q.X, Y = -Q.Y, Z = -Q.Z, W = Q.W;
	const float X2 = X + X, Y2 = Y + Y, Z2 = Z + Z;
	const float XX = X * X2, XY = X * Y2, XZ = X * Z2, YY = Y * Y2, YZ = Y * Z2, ZZ = Z * Z2, WX = W * X2, WY = W * Y2, WZ = W * Z2;
	FAxes A;
	A.X = FUSVector(1.f - (YY + ZZ), XY + WZ, XZ - WY);
	A.Y = FUSVector(XY - WZ, 1.f - (XX + ZZ), YZ + WX);
	A.Z = FUSVector(XZ + WY, YZ - WX, 1.f - (XX + YY));
	return OfAxes(A);
}

FUSQuat USRotation::About(const FUSVector& Axis, float Angle)
{
	const FUSVector N = Normal(Axis);
	const double Half = double(0.5f * Angle);
	const float Sine = float(FMath::Sin(Half));
	FUSQuat Q;
	Q.X = N.X * Sine;
	Q.Y = N.Y * Sine;
	Q.Z = N.Z * Sine;
	Q.W = float(FMath::Cos(Half));
	return Q;
}

FUSQuat USRotation::Multiply(const FUSQuat& A, const FUSQuat& B)
{
	FUSQuat Q;
	Q.X = A.W * B.X + A.X * B.W + A.Y * B.Z - A.Z * B.Y;
	Q.Y = A.W * B.Y - A.X * B.Z + A.Y * B.W + A.Z * B.X;
	Q.Z = A.W * B.Z + A.X * B.Y - A.Y * B.X + A.Z * B.W;
	Q.W = A.W * B.W - A.X * B.X - A.Y * B.Y - A.Z * B.Z;
	return Q;
}

FUSVector USRotation::Turn(const FUSVector& V, const FUSQuat& Q)
{
	const FUSVector U(Q.X, Q.Y, Q.Z);
	const FUSVector Across(U.Y * V.Z - U.Z * V.Y, U.Z * V.X - U.X * V.Z, U.X * V.Y - U.Y * V.X);
	return U * (2.f * Dot(U, V)) + V * (Q.W * Q.W - Dot(U, U)) + Across * (2.f * Q.W);
}

#endif
