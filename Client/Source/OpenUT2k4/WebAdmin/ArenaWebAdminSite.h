#pragma once

#include "../ArenaAdmin.h"
#include "ArenaWebAdmin.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AArenaGameMode;
class AArenaGameState;

namespace ArenaWebAdmin
{
/** One answer: xWebAdmin.UTServerAdmin with its xWebQueryCurrent, xWebQueryDefaults and xWebQueryAdmins. */
class FSite
{
public:
	FSite(UWorld* InWorld, const ArenaAdmin::FUser& InUser, const FRequest& InRequest);
	void Answer(FReply& Reply);

private:
	// templates: "<%Name%>" and "<!-- #include file="..." -->"
	void Put(const TCHAR* Name, const FString& Html) { Values.Add(FString(Name).ToLower(), Html); }
	/** Text of somebody else: names of players, what was typed. */
	void PutText(const TCHAR* Name, const FString& Text) { Put(Name, Encode(Text)); }
	FString Load(const FString& File) const;
	FString Fill(const FString& Template, int32 Depth = 0) const;
	FString Include(const TCHAR* Name) const { return Fill(Load(FString(Name) + TEXT(".inc"))); }
	void Show(const TCHAR* Page) { Out = Fill(Load(FString(Page) + TEXT(".htm"))); }
	void ShowMessage(const FString& Title, const FString& Message);
	void Denied();
	void Status(const FString& Message, bool bGood);
	void MapTitle();

	static FString Encode(const FString& Text);
	/** (HtmlEncode of the original, which keeps words together) */
	static FString Nowrap(const FString& Text) { return Encode(Text).Replace(TEXT(" "), TEXT("&nbsp;")); }
	static FString Link(const FString& URL, const FString& Html);
	static FString Escape(const FString& Text);
	FString Cell(const TCHAR* Kind, const FString& Html);
	FString Row(const TCHAR* Kind, const FString& Cells);
	FString CheckBox(const FString& Name, bool bOn, bool bDisabled = false);
	FString TextBox(const FString& Name, int32 Size, int32 Length, const FString& Value);
	FString Button(const TCHAR* Name, const FString& Caption);
	FString Radio(const TCHAR* Name, const TCHAR* Value, bool bOn);
	FString Select(const FString& Name, const FString& Options);
	static FString Option(const FString& Value, const FString& Text, bool bSelected);
	FString GameTypes(const FString& Mode, bool bClass) const;

	bool Can(const TCHAR* Privileges) const;
	FString Words(const TCHAR* Class, const TCHAR* Key, const TCHAR* Ours) const;
	FString GameName(const FString& Mode) const;

	void RootFrame();
	void Header();
	bool Current(const FString& Page);
	void Players();
	void Game();
	void Console();
	void Mutators();
	void Bots();
	bool Defaults(const FString& Page);
	void DefaultsMenu();
	void Maps();
	void Rules();
	void Policies();
	bool Admins(const FString& Page);
	void Account();
	void BrowseUsers();
	void EditUser(bool bNew);
	void UserGroups(bool bManaged);
	void BrowseGroups();
	void EditGroup(bool bNew);
	void Travel(const FString& URL);

	/** Those of one's own groups that this one may give or take. */
	TArray<FString> GetOwnGroups() const;
	/** Not only xAdminUser.CanManageUser: nobody gets hold of a master who isn't one. */
	bool MayEdit(const ArenaAdmin::FUser& Whom) const;
	FString Rights(const FString& Has, bool bReadOnly);
	FString TakeRights(const FString& Old) const;

	TWeakObjectPtr<UWorld> World;
	AArenaGameMode* Mode = nullptr;
	AArenaGameState* State = nullptr;
	const ArenaAdmin::FUser User;
	const FRequest& Request;
	TMap<FString, FString> Values;
	FString Out;
};
}
