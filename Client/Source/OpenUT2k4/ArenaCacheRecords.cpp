#include "ArenaCacheRecords.h"
#include "ArenaContent.h"
#include "ArenaLocalMessages.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

TArray<FString> ArenaCacheRecords::SplitTopLevel(const FString& In)
{
	TArray<FString> Out;
	FString S = In.TrimStartAndEnd();
	if (S.StartsWith(TEXT("(")) && S.EndsWith(TEXT(")")))
	{
		S = S.Mid(1, S.Len() - 2);
	}
	FString Cur;
	bool bQuote = false;
	int32 Depth = 0;
	for (const TCHAR C : S)
	{
		if (C == TEXT('"')) bQuote = !bQuote;
		if (!bQuote && C == TEXT('(')) ++Depth;
		if (!bQuote && C == TEXT(')')) --Depth;
		if (!bQuote && Depth == 0 && C == TEXT(','))
		{
			Out.Add(Cur.TrimStartAndEnd());
			Cur.Reset();
			continue;
		}
		Cur.AppendChar(C);
	}
	if (!Cur.IsEmpty())
	{
		Out.Add(Cur.TrimStartAndEnd());
	}
	return Out;
}

FString ArenaCacheRecords::Unquote(const FString& In)
{
	FString S = In.TrimStartAndEnd();
	if (S.Len() >= 2 && S.StartsWith(TEXT("\"")) && S.EndsWith(TEXT("\"")))
	{
		S = S.Mid(1, S.Len() - 2);
	}
	return S;
}

TMap<FString, FString> ArenaCacheRecords::ParseStruct(const FString& In)
{
	TMap<FString, FString> M;
	for (const FString& Part : SplitTopLevel(In))
	{
		FString K, V;
		if (Part.Split(TEXT("="), &K, &V))
		{
			K = K.TrimStartAndEnd();
			if (!M.Contains(K))
			{
				M.Add(K, Unquote(V));
			}
		}
	}
	return M;
}

FString ArenaCacheRecords::LocRef(const FString& Ref, const FString& Fallback)
{
	TArray<FString> P;
	Ref.ParseIntoArray(P, TEXT("."));
	FString V;
	if (P.Num() == 3 && ArenaLocalMessages::Localize(P[0], P[1], P[2], V) && !V.IsEmpty())
	{
		return V;
	}
	return Fallback;
}

TArray<ArenaCacheRecords::FRecord> ArenaCacheRecords::Read(const TCHAR* Kind)
{
	TArray<FString> Files;
	// the content cache's copies (ArenaConvLocalization), else the install's own
	const FString Install = ArenaContent::FindUT2004Install();
	for (const FString& Dir : { ArenaContent::GetCacheDir() / TEXT("localization"), Install.IsEmpty() ? FString() : Install / TEXT("System") })
	{
		if (Files.IsEmpty() && !Dir.IsEmpty())
		{
			TArray<FString> Names;
			IFileManager::Get().FindFiles(Names, *(Dir / TEXT("*.ucl")), true, false);
			// (the game's own come first: weapon classes name crosshairs by their number)
			const FString Own = TEXT("CacheRecords.ucl");
			Names.Sort([&Own](const FString& A, const FString& B)
			{
				const bool bA = A.Equals(Own, ESearchCase::IgnoreCase), bB = B.Equals(Own, ESearchCase::IgnoreCase);
				return bA != bB ? bA : A < B;
			});
			for (const FString& Name : Names)
			{
				Files.Add(Dir / Name);
			}
		}
	}
	const FString User = ArenaContent::GetUserContentDir();
	if (!User.IsEmpty() && IFileManager::Get().DirectoryExists(*User))
	{
		TArray<FString> Names;
		IFileManager::Get().FindFilesRecursive(Names, *User, TEXT("*.ucl"), true, false);
		Files.Append(Names);
	}
	const FString Start = FString(Kind) + TEXT("=");
	TArray<FRecord> Records;
	for (const FString& File : Files)
	{
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *File);
		for (const FString& Line : Lines)
		{
			if (Line.StartsWith(Start))
			{
				Records.Add(ParseStruct(Line.Mid(Start.Len())));
			}
		}
	}
	return Records;
}
