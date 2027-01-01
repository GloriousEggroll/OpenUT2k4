#pragma once

#include "CoreMinimal.h"

class UWorld;

/**
 * The web page from which a game that we host is administrated: UT2004's UWeb.WebServer and xWebAdmin.UTServerAdmin ("/ServerAdmin").
 * It is off unless the host asks for it (Host Game, [UWeb.WebServer] bEnabled of the server's ini), and only those of ArenaAdmin get in.
 * The pages are filled from the templates of the player's own UT2004 (its Web folder); without them there are plain ones of ours.
 * See Server/Docs/DedicatedServer.md "Web page".
 *
 * As with the original the password goes over the network unprotected (HTTP): for more than one's own network it needs a tunnel in front.
 */
namespace ArenaWebAdmin
{
	/** Address: empty for every one of this computer. Again with the same values: nothing happens. */
	OPENUT2K4_API bool Start(const FString& Address, int32 Port);
	OPENUT2K4_API void Stop();
	OPENUT2K4_API bool IsRunning();
	/** UTServerAdminSpectator.AddMessage: a line for the page "Server Console". */
	OPENUT2K4_API void Note(const FString& Text);
	OPENUT2K4_API const TArray<FString>& GetNotes();

	struct FRequest
	{
		struct FVar
		{
			FString Name, Value;
			/** From the form itself, not from the address: only such a one may change something. */
			bool bForm = false;
		};
		bool bPost = false;
		/** Behind "/ServerAdmin/". */
		FString Page;
		TArray<FVar> Vars;

		FString Get(const TCHAR* Name, const FString& Default = FString()) const;
		/** All of that name (lists of which several are chosen). */
		TArray<FString> GetAll(const TCHAR* Name) const;
		/** Of the form. */
		FString Sent(const TCHAR* Name) const;
		bool Has(const TCHAR* Name) const { return !Sent(Name).IsEmpty(); }
		static void Decode(const FString& Text, bool bForm, TArray<FVar>& Out);
	};

	struct FReply
	{
		int32 Code = 200;
		FString Type = TEXT("text/html; charset=utf-8");
		TArray<uint8> Body;
		void Set(const FString& Text);
	};

	/** The folder of the templates ("Web" of UT2004); empty: ours. */
	OPENUT2K4_API FString GetFolder();
	/** One of our own templates ("header.inc"); null: there is none. */
	const TCHAR* GetOwnTemplate(const FString& Name);
	/** A picture or a style sheet. */
	bool ReadFile(const FString& Name, TArray<uint8>& Out);
}
