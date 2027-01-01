// Actor.ConsoleCommand of a game that UT2004's own code runs: what an administrator's "admin ..." ends in, too.

#include "ArenaScriptServer.h"

#include "ArenaScriptProps.h"
#include "ArenaScriptReplication.h"
#include "../Net/UE2ServerConnection.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptRuntime.h"

// Everything here was measured with a mutator on UT2004's own server (CamCmd: the same exec function in every place where
// one could be, every kind of parameter, and "set" with living objects of a class and of one derived from it).
namespace
{
	/** The next word of a line; one in quotation marks is taken without them. */
	FString TakeWord(const TCHAR*& In)
	{
		while (*In == TEXT(' '))
		{
			++In;
		}
		FString Word;
		if (*In == TEXT('"'))
		{
			for (++In; *In && *In != TEXT('"'); ++In)
			{
				Word += *In;
			}
			In += *In ? 1 : 0;
			return Word;
		}
		for (; *In && *In != TEXT(' '); ++In)
		{
			Word += *In;
		}
		return Word;
	}

	/** Runs the line if its first word is an exec function of that object. */
	bool RunExec(FUSObject* Its, const FString& Name, const TCHAR* In, FString& Out)
	{
		FUSFunction* const F = Its && !Its->IsPendingKill() ? USVM::FindFunction(Its, FName(*Name)) : nullptr;
		if (!F || !(F->FunctionFlags & USFlags::FUNC_Exec))
		{
			return false;
		}
		int32 Last = INDEX_NONE;
		for (int32 i = 0; i < F->Parms.Num(); ++i)
		{
			Last = F->Parms[i] != F->ReturnProperty ? i : Last;
		}
		FUSParms Parms(F);
		for (int32 i = 0; i <= Last; ++i)
		{
			const FUSProperty* const P = Parms.ParmProp(i);
			uint8* const At = Parms.ParmAddr(i);
			if (!P || !At || P == F->ReturnProperty)
			{
				continue;
			}
			while (*In == TEXT(' '))
			{
				++In;
			}
			if (P->Type == EUSType::Str)
			{
				// (the last one has the rest of the line as it is, with quotation marks and spaces)
				*reinterpret_cast<FString*>(At) = i == Last ? FString(In) : TakeWord(In);
				continue;
			}
			if (P->Type == EUSType::Int || P->Type == EUSType::Float || P->Type == EUSType::Byte || P->Type == EUSType::Name)
			{
				// (what isn't there, or no number, is 0)
				const FString Word = TakeWord(In);
				switch (P->Type)
				{
				case EUSType::Int: *reinterpret_cast<int32*>(At) = FCString::Atoi(*Word); break;
				case EUSType::Float: *reinterpret_cast<float*>(At) = FCString::Atof(*Word); break;
				case EUSType::Byte: *At = uint8(FCString::Atoi(*Word)); break;
				default: *reinterpret_cast<FName*>(At) = Word.IsEmpty() ? FName() : FName(*Word); break;
				}
				continue;
			}
			if (P->Type == EUSType::Class || P->Type == EUSType::Object)
			{
				const FString Word = TakeWord(In);
				const FUSRuntime& Runtime = FUSRuntime::Get();
				*reinterpret_cast<FUSObject**>(At) = Word.IsEmpty() ? nullptr : Word.Contains(TEXT(".")) ? FUSRuntime::Get().FindClass(Word) : Runtime.FindLoadedClass(FName(*Word));
				continue;
			}
			// (a structure has to be there in full; the original takes no bool at all)
			if (P->Type == EUSType::Bool || *In != TEXT('(') || !P->ImportText(In, At))
			{
				Out = FString::Printf(TEXT("%s: Bad or missing property %s"), *F->Name.ToString(), *P->Name.ToString());
				return true;
			}
		}
		Parms.Call(Its); // (what it returns is not for the console)
		return true;
	}

	/** "set Class Property Value": the class's default, and every object there is of it or of a class made from it (not their defaults). */
	void Set(const FUSWorld& World, const TCHAR* In, FString& Out)
	{
		FUSRuntime& Runtime = FUSRuntime::Get();
		const FString Target = TakeWord(In), Name = TakeWord(In);
		FUSClass* const Kind = Target.Contains(TEXT(".")) ? Runtime.FindClass(Target) : Runtime.FindLoadedClass(FName(*Target));
		if (!Kind || !Kind->EnsureLoaded())
		{
			Out = TEXT("Unrecognized class ") + Target;
			return;
		}
		const FUSProperty* const P = Kind->FindPropertyByName(FName(*Name));
		if (!P)
		{
			Out = TEXT("Unrecognized property ") + Name;
			return;
		}
		while (*In == TEXT(' '))
		{
			++In;
		}
		if (!*In)
		{
			return;
		}
		const auto Put = [P, In](FUSObject* Its)
		{
			if (!Its || !Its->Data)
			{
				return;
			}
			if (P->Type == EUSType::Str)
			{
				*reinterpret_cast<FString*>(Its->Data + P->Offset) = In;
				return;
			}
			const TCHAR* Text = In;
			P->ImportText(Text, Its->Data + P->Offset); // (of an array the first)
		};
		Put(Kind->GetDefaultObject());
		for (FUSObject* const Its : TArray<FUSObject*>(World.GetObjects()))
		{
			if (!Its->IsPendingKill() && Its->IsA(Kind))
			{
				Put(Its);
			}
		}
	}
}

bool FUSServerGame::RunConsoleCommand(FUSObject* From, const FString& Command, FString& Out)
{
	const TCHAR* In = *Command;
	const FString Verb = TakeWord(In);
	if (Verb.IsEmpty())
	{
		return false;
	}
	// the game is asked first, and by any actor; an administrator's commands and the player's own only by a player
	// (not asked: mutators, game rules, AccessControl, the PlayerReplicationInfo, the weapon)
	if (RunExec(Game, Verb, In, Out))
	{
		return true;
	}
	if (From && FArenaServerProps::Is(*From, ServerProps().PlayerController))
	{
		// (the CheatManager there is in single player alone, and it comes first: measured there)
		const auto Its = [From](const TCHAR* Name)
		{
			const FUSProperty* const P = From->FindProperty(FName(Name));
			return P && P->Type == EUSType::Object ? *reinterpret_cast<FUSObject* const*>(From->Data + P->Offset) : nullptr;
		};
		if (RunExec(Its(TEXT("CheatManager")), Verb, In, Out) || RunExec(Its(TEXT("AdminManager")), Verb, In, Out) || RunExec(From, Verb, In, Out))
		{
			return true;
		}
		if (Verb.Equals(TEXT("getping"), ESearchCase::IgnoreCase))
		{
			const FUE2ServerConnection* const Conn = Net ? Net->ConnOf(From) : nullptr;
			Out = Conn ? FString::Printf(TEXT(" %d"), Conn->PingMs) : FString();
			return true;
		}
	}
	if (Verb.Equals(TEXT("servertravel"), ESearchCase::IgnoreCase))
	{
		if (FUSFunction* const F = USVM::FindFunction(Level, TEXT("ServerTravel")))
		{
			FUSParms(F).Str(FString(In).TrimStartAndEnd()).Bool(false).Call(Level);
		}
		return true;
	}
	if (Verb.Equals(TEXT("set"), ESearchCase::IgnoreCase))
	{
		// (the original writes config variables to the .ini with it: here the player's files stay as they are, and it is over with the server)
		Set(*this, In, Out);
		return true;
	}
	return false;
}
