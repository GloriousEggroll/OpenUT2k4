#include "UE2Demo.h"
#include "../ArenaContent.h"
#include "UE2NetLog.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace UE2DemoLocal
{
	constexpr char Magic[] = "UT2004 DEMO FILE\x1a";
	constexpr int32 MagicLength = 17;
	constexpr int32 Version = 0x40e;

	struct FBytes
	{
		const uint8* Data;
		int64 Num;
		int64 At = 0;
		bool bBad = false;

		uint8 Byte()
		{
			bBad |= At >= Num;
			return bBad ? 0 : Data[At++];
		}
		int32 Int()
		{
			const uint32 A = Byte(), B = Byte(), C = Byte(), D = Byte();
			return int32(A | (B << 8) | (C << 16) | (D << 24));
		}
		int32 Index()
		{
			const uint8 First = Byte();
			uint32 V = First & 0x3f;
			bool bMore = (First & 0x40) != 0;
			for (int32 Shift = 6; bMore && Shift < 32 && !bBad; Shift += 7)
			{
				const uint8 B = Byte();
				V |= uint32(B & 0x7f) << Shift;
				bMore = (B & 0x80) != 0;
			}
			return First & 0x80 ? -int32(V) : int32(V);
		}
		FString String()
		{
			const int32 Length = Index();
			FString Out;
			const bool bWide = Length < 0;
			const int64 Count = FMath::Abs(int64(Length));
			if (Count > 4096 || At + Count * (bWide ? 2 : 1) > Num)
			{
				bBad = true;
				return Out;
			}
			for (int64 i = 0; i < Count; ++i)
			{
				uint32 C = Byte();
				C |= bWide ? uint32(Byte()) << 8 : 0u;
				if (C)
				{
					Out.AppendChar(TCHAR(C));
				}
			}
			return Out;
		}
	};

	bool Parse(FBytes& In, UE2Demo::FHeader& Out)
	{
		if (In.Num < MagicLength || FMemory::Memcmp(In.Data, Magic, MagicLength) != 0)
		{
			return false;
		}
		In.At = MagicLength;
		if (In.Int() != Version)
		{
			return false;
		}
		Out.Map = In.String();
		Out.GameClass = In.String();
		Out.GoalScore = In.Int();
		Out.TimeLimit = In.Int();
		Out.Client = In.Int();
		Out.Recorder = In.String();
		Out.Date = In.String();
		const int32 Count = In.Int();
		if (In.bBad || Count < 0 || Count > 10000)
		{
			return false;
		}
		for (int32 i = 0; i < Count && !In.bBad; ++i)
		{
			UE2Demo::FPackage& P = Out.Packages.AddDefaulted_GetRef();
			P.Name = In.String();
			P.Guid.A = uint32(In.Int());
			P.Guid.B = uint32(In.Int());
			P.Guid.C = uint32(In.Int());
			P.Guid.D = uint32(In.Int());
			P.Generation = In.Int();
		}
		return !In.bBad;
	}

	void PutInt(TArray<uint8>& Out, int32 V)
	{
		for (int32 i = 0; i < 4; ++i)
		{
			Out.Add(uint8(uint32(V) >> (8 * i)));
		}
	}

	void PutString(TArray<uint8>& Out, const FString& S)
	{
		if (S.IsEmpty())
		{
			Out.Add(0);
			return;
		}
		bool bWide = false;
		for (const TCHAR C : S)
		{
			bWide |= uint32(C) > 255;
		}
		uint32 V = uint32(S.Len() + 1);
		Out.Add(uint8((V & 0x3f) | (V > 0x3f ? 0x40 : 0) | (bWide ? 0x80 : 0)));
		for (V >>= 6; V; V >>= 7)
		{
			Out.Add(uint8((V & 0x7f) | (V > 0x7f ? 0x80 : 0)));
		}
		for (int32 i = 0; i <= S.Len(); ++i)
		{
			const uint32 C = i < S.Len() ? uint32(S[i]) : 0u;
			Out.Add(uint8(C));
			if (bWide)
			{
				Out.Add(uint8(C >> 8));
			}
		}
	}
}

using namespace UE2DemoLocal;

FString UE2Demo::GetFolder()
{
	return ArenaContent::GetUserDataDir() / TEXT("Demos");
}

TArray<FString> UE2Demo::FindAll()
{
	TArray<FString> Folders = { GetFolder() };
	if (const FString Install = ArenaContent::FindUT2004Install(); !Install.IsEmpty())
	{
		Folders.AddUnique(Install / TEXT("Demos"));
	}
	const FString Home = FPlatformMisc::GetEnvironmentVariable(TEXT("HOME"));
	if (!Home.IsEmpty())
	{
		Folders.AddUnique(Home / TEXT(".ut2004/Demos"));
	}
	TArray<TPair<FDateTime, FString>> Files;
	for (const FString& Folder : Folders)
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *(Folder / (FString(TEXT("*")) + Extension)), true, false);
		for (const FString& Name : Names)
		{
			Files.Emplace(IFileManager::Get().GetTimeStamp(*(Folder / Name)), Folder / Name);
		}
	}
	Files.Sort([](const TPair<FDateTime, FString>& A, const TPair<FDateTime, FString>& B) { return A.Key > B.Key; });
	TArray<FString> Out;
	for (const TPair<FDateTime, FString>& F : Files)
	{
		Out.Add(F.Value);
	}
	return Out;
}

FString UE2Demo::Find(const FString& Name)
{
	const FString Clean = Name.TrimStartAndEnd().TrimQuotes();
	if (Clean.IsEmpty())
	{
		return FString();
	}
	if (Clean.EndsWith(Extension, ESearchCase::IgnoreCase) && FPaths::FileExists(Clean))
	{
		return Clean;
	}
	const FString Base = Clean.EndsWith(Extension, ESearchCase::IgnoreCase) ? Clean.LeftChop(FCString::Strlen(Extension)) : Clean;
	for (const FString& File : FindAll())
	{
		if (FPaths::GetBaseFilename(File).Equals(FPaths::GetCleanFilename(Base), ESearchCase::IgnoreCase))
		{
			return File;
		}
	}
	return FString();
}

bool UE2Demo::ReadHeader(const FString& File, FHeader& Out)
{
	const TUniquePtr<FArchive> Ar(IFileManager::Get().CreateFileReader(*File));
	if (!Ar)
	{
		return false;
	}
	TArray<uint8> Bytes;
	Bytes.SetNumUninitialized(int32(FMath::Min<int64>(Ar->TotalSize(), 256 * 1024)));
	Ar->Serialize(Bytes.GetData(), Bytes.Num());
	FBytes In = { Bytes.GetData(), Bytes.Num() };
	return Parse(In, Out);
}

bool UE2Demo::FReader::Open(const FString& File, FString& OutError)
{
	if (!FFileHelper::LoadFileToArray(Data, *File))
	{
		OutError = TEXT("the file cannot be read");
		return false;
	}
	FBytes In = { Data.GetData(), Data.Num() };
	if (!Parse(In, Header))
	{
		OutError = TEXT("this is not a UT2004 demo");
		return false;
	}
	At = In.At;
	// how long it is; and a last packet that was cut off ends it
	int64 End = At;
	int32 Last = -1;
	while (End + 12 <= Data.Num())
	{
		FBytes E = { Data.GetData(), Data.Num(), End };
		const int32 Bits = E.Int();
		float Delta = 0.f;
		FMemory::Memcpy(&Delta, &Bits, 4);
		const int32 Its = E.Int(), Num = E.Int();
		if (Num < 0 || Num > 65536 || E.At + Num > Data.Num() || !(Delta >= 0.f && Delta < 3600.f))
		{
			break;
		}
		Length += Its != Last ? double(Delta) : 0.0;
		Last = Its;
		End = E.At + Num;
	}
	Data.SetNum(End);
	Peek();
	return true;
}

bool UE2Demo::FReader::Peek()
{
	if (AtEnd())
	{
		return false;
	}
	FBytes E = { Data.GetData(), Data.Num(), At };
	const int32 Bits = E.Int();
	if (const int32 Its = E.Int(); Its != Frame)
	{
		float Delta = 0.f;
		FMemory::Memcpy(&Delta, &Bits, 4);
		Frame = Its;
		NextTime += Delta;
	}
	return true;
}

bool UE2Demo::FReader::Next(double Time, TArrayView<const uint8>& OutPacket)
{
	while (!AtEnd() && NextTime <= Time)
	{
		FBytes E = { Data.GetData(), Data.Num(), At + 8 };
		const int32 Num = E.Int();
		OutPacket = TArrayView<const uint8>(Data.GetData() + E.At, Num);
		At = E.At + Num;
		Peek();
		if (Num > 0)
		{
			return true;
		}
	}
	return false;
}

bool UE2Demo::FWriter::Open(const FString& File, const FHeader& Header)
{
	Close();
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
	Ar.Reset(IFileManager::Get().CreateFileWriter(*File));
	if (!Ar)
	{
		return false;
	}
	TArray<uint8> Out;
	Out.Append(reinterpret_cast<const uint8*>(Magic), MagicLength);
	PutInt(Out, Version);
	PutString(Out, Header.Map);
	PutString(Out, Header.GameClass);
	PutInt(Out, Header.GoalScore);
	PutInt(Out, Header.TimeLimit);
	PutInt(Out, Header.Client);
	PutString(Out, Header.Recorder);
	PutString(Out, Header.Date);
	PutInt(Out, Header.Packages.Num());
	for (const FPackage& P : Header.Packages)
	{
		PutString(Out, P.Name);
		for (const uint32 Part : { P.Guid.A, P.Guid.B, P.Guid.C, P.Guid.D })
		{
			PutInt(Out, int32(Part));
		}
		PutInt(Out, P.Generation);
	}
	Ar->Serialize(Out.GetData(), Out.Num());
	Frame = 0;
	Delta = 0.f;
	return true;
}

void UE2Demo::FWriter::Entry(const uint8* Bytes, int32 Num)
{
	TArray<uint8> Out;
	int32 Bits = 0;
	FMemory::Memcpy(&Bits, &Delta, 4);
	PutInt(Out, Bits);
	PutInt(Out, Frame);
	PutInt(Out, Num);
	Out.Append(Bytes, Num);
	Ar->Serialize(Out.GetData(), Out.Num());
}

void UE2Demo::FWriter::BeginFrame(float DeltaSeconds)
{
	if (Ar)
	{
		++Frame;
		Delta = DeltaSeconds;
		Entry(nullptr, 0);
	}
}

void UE2Demo::FWriter::Packet(const uint8* Bytes, int32 Num)
{
	if (Ar && Num > 0)
	{
		Entry(Bytes, Num);
	}
}

void UE2Demo::FWriter::Close()
{
	if (Ar)
	{
		Ar->Close();
		Ar.Reset();
	}
}
