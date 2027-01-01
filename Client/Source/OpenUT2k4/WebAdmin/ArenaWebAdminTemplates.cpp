#include "ArenaWebAdmin.h"

/**
 * Plain pages for a server whose UT2004 has no Web folder. They know the same words between "<%" and "%>" as the original's templates
 * (ArenaWebAdminSite fills both), and are written by us.
 */
namespace ArenaWebAdmin
{
namespace
{
	struct FTemplate
	{
		const TCHAR* Name;
		const TCHAR* Text;
	};

#define PAGE_HEAD TEXT("<!DOCTYPE html><html><head><meta charset=\"<%charset%>\"><title><%ServerName%> - OpenUT2k4</title><%RefreshMeta%><link rel=\"stylesheet\" type=\"text/css\" href=\"<%CSS%>\"></head>")
#define FRAMES(Kind, Sizes, A, AName, B, BName) PAGE_HEAD TEXT("<frameset ") TEXT(Kind) TEXT("=\"") TEXT(Sizes) TEXT("\" border=\"0\"><frame src=\"") TEXT(A) TEXT("\" name=\"") TEXT(AName) TEXT("\"><frame src=\"") TEXT(B) TEXT("\" name=\"") TEXT(BName) TEXT("\"></frameset></html>")
#define FORM TEXT("<!-- #include file=\"header.inc\" --><form method=\"post\" action=\"<%PostAction%>\">")
#define END_FORM TEXT("</form><!-- #include file=\"footer.inc\" -->")
#define SUBMIT TEXT("<p><input type=\"submit\" name=\"<%SubmitName%>\" value=\"<%SubmitValue%>\"> <input type=\"reset\" value=\"Reset\"></p>")
#define USER_FIELDS TEXT("<table><tr><td>Name</td><td><input type=\"hidden\" name=\"edit\" value=\"<%NameValue%>\"><input type=\"text\" name=\"Username\" maxlength=\"16\" value=\"<%NameValue%>\"></td></tr>") \
	TEXT("<tr><td>Password</td><td><input type=\"password\" name=\"Password\" maxlength=\"64\" autocomplete=\"new-password\"></td></tr><tr><td>Privileges</td><td><%PrivTable%></td></tr>")
#define GROUP_FIELDS TEXT("<table><tr><td>Group</td><td><input type=\"hidden\" name=\"edit\" value=\"<%NameValue%>\"><input type=\"text\" name=\"GroupName\" maxlength=\"16\" value=\"<%NameValue%>\"></td></tr>") \
	TEXT("<tr><td>Privileges</td><td><%PrivTable%></td></tr><tr><td>Level for settings</td><td><input type=\"text\" name=\"GameSec\" size=\"4\" maxlength=\"3\" value=\"<%GameSecValue%>\"></td></tr></table>")

	const FTemplate Templates[] = {
		{ TEXT("ut2003.css"), TEXT("body{background:#1b2735;color:#d7dee6;font:14px sans-serif;margin:12px}a{color:#ffc861;text-decoration:none}a:hover{text-decoration:underline}h1{font-size:18px;margin:0 0 4px}")
			TEXT("table{border-collapse:collapse}td,th{padding:3px 8px;text-align:left;vertical-align:top}input,select{background:#101923;color:#e8edf2;border:1px solid #4b6078;padding:3px 6px}")
			TEXT("input[type=submit],input[type=reset]{background:#2f4a66;cursor:pointer}.help{color:#93a3b4;margin:0 0 14px}.group{background:#2b3b4d}nav a{display:block;margin:5px 0}.top a,.top span{margin-right:22px}.off{color:#67788a}") },
		{ TEXT("rootframe.htm"), FRAMES("rows", "76,*", "<%HeaderURI%>", "menu", "<%BottomURI%>", "menumain") },
		{ TEXT("currentframe.htm"), FRAMES("cols", "210,*", "<%IndexURI%>", "index", "<%MainURI%>", "main") },
		{ TEXT("defaultsframe.htm"), FRAMES("cols", "210,*", "<%IndexURI%>", "index", "<%MainURI%>", "main") },
		{ TEXT("adminsframe.htm"), FRAMES("cols", "210,*", "<%IndexURI%>", "index", "<%MainURI%>", "main") },
		{ TEXT("current_console.htm"), FRAMES("rows", "*,60", "<%LogURI%>#END", "log", "<%SayURI%>", "say") },
		{ TEXT("header.inc"), PAGE_HEAD TEXT("<body><h1><%Section%></h1><div><%SubTitle%></div><p class=\"help\"><%PageHelp%></p><%Status%>") },
		{ TEXT("footer.inc"), TEXT("</body></html>") },
		{ TEXT("menuheader.inc"), PAGE_HEAD TEXT("<body><nav>") },
		{ TEXT("menufooter.inc"), TEXT("</nav></body></html>") },
		{ TEXT("message.htm"), TEXT("<!-- #include file=\"header.inc\" --><%Message%><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("mainmenu.htm"), PAGE_HEAD TEXT("<body class=\"top\"><h1>OpenUT2k4: web administration</h1><%HeaderMenu%><span>|</span><span><%AdminName%></span></body></html>") },
		{ TEXT("mainmenu_item.inc"), TEXT("<a href=\"<%MenuLink%>\" target=\"_parent\"><%MenuTitle%></a>") },
		{ TEXT("mainmenu_itemd.inc"), TEXT("<span class=\"off\"><%MenuTitle%></span>") },
		{ TEXT("cell_left.inc"), TEXT("<td><%Content%></td>") },
		{ TEXT("cell_center.inc"), TEXT("<td style=\"text-align:center\"><%Content%></td>") },
		{ TEXT("cell_left_nowrap.inc"), TEXT("<td nowrap><%Content%></td>") },
		{ TEXT("cell_center_nowrap.inc"), TEXT("<td nowrap style=\"text-align:center\"><%Content%></td>") },
		{ TEXT("cell_colspan.inc"), TEXT("<td colspan=\"<%SpanLength%>\"><%SpanContent%></td>") },
		{ TEXT("row_left.inc"), TEXT("<tr><%RowContent%></tr>") },
		{ TEXT("row_center.inc"), TEXT("<tr><%RowContent%></tr>") },
		{ TEXT("checkbox.inc"), TEXT("<input type=\"checkbox\" name=\"<%CheckName%>\" value=\"True\"<%Checked%><%Disabled%>>") },
		{ TEXT("textbox.inc"), TEXT("<input type=\"text\" name=\"<%TextName%>\" value=\"<%TextValue%>\" <%TextSize%> <%TextLength%>>") },
		{ TEXT("submit_button.inc"), TEXT("<input type=\"submit\" name=\"<%SubmitName%>\" value=\"<%SubmitValue%>\">") },
		{ TEXT("radio_button.inc"), TEXT("<input type=\"radio\" name=\"<%RadioGroup%>\" value=\"<%RadioValue%>\"<%Selected%>>") },
		{ TEXT("select.inc"), TEXT("<select name=\"<%SelectName%>\"><%ListOptions%></select>") },
		{ TEXT("current_menu.htm"), TEXT("<!-- #include file=\"menuheader.inc\" --><a href=\"<%GameURI%>\" target=\"_parent\"><%GameLink%></a><a href=\"<%PlayersURI%>\" target=\"_parent\"><%PlayerLink%></a>")
			TEXT("<a href=\"<%ConsoleURI%>\" target=\"_parent\"><%ConsoleLink%></a><a href=\"<%MutatorsURI%>\" target=\"_parent\"><%MutatorLink%></a><a href=\"<%BotsURI%>\" target=\"_parent\"><%BotsLink%></a>")
			TEXT("<br><a href=\"<%RestartURI%>\" target=\"_parent\"><%RestartLink%></a><!-- #include file=\"menufooter.inc\" -->") },
		{ TEXT("current_players.htm"), FORM TEXT("<p><input type=\"submit\" name=\"Refresh\" value=\"Refresh\"> <%MinPlayerPart%></p><table><tr class=\"group\"><%TableHeaders%></tr><%PlayerList%></table><p><%KickButton%></p>") END_FORM },
		{ TEXT("current_players_list_head.inc"), TEXT("<th><%HeadTitle%></th>") },
		{ TEXT("current_players_list_head_link.inc"), TEXT("<th><a href=\"<%PostAction%>?Sort=<%HeadTitle%>&amp;Last=<%Sort%><%ReverseSort%>\"><%HeadTitle%></a></th>") },
		{ TEXT("current_players_minp.inc"), TEXT("Minimum players: <input type=\"text\" name=\"MinPlayers\" size=\"2\" maxlength=\"2\" value=\"<%MinPlayers%>\"> <input type=\"submit\" name=\"SetMinPlayers\" value=\"Set\">") },
		{ TEXT("current_game.htm"), FORM TEXT("<table><tr><td>Game type</td><%GameTypeSelect%><td><%GameTypeButton%></td></tr><tr><td>Map</td><%MapSelect%><td><%MapButton%></td></tr></table><br><%GameState%>") END_FORM },
		{ TEXT("current_game_stat_table.inc"), TEXT("<table><tr class=\"group\"><th>Player</th><th>Kills</th><th>Deaths</th><th>Suicides</th><th>Sprees</th><th>Multi kills</th></tr><%StatRows%></table>") },
		{ TEXT("current_game_stat_table_row.inc"), TEXT("<tr><td><%PlayerName%></td><td><%Kills%></td><td><%Deaths%></td><td><%Suicides%></td><td><%Sprees%></td><td><%MultiKills%></td></tr>") },
		{ TEXT("current_console_log.htm"), TEXT("<!-- #include file=\"header.inc\" --><%LogText%><a id=\"END\"></a><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("current_console_send.htm"), PAGE_HEAD TEXT("<body><form method=\"post\" action=\"<%PostAction%>\" target=\"_parent\"><input type=\"text\" name=\"SendText\" size=\"60\" maxlength=\"200\" value=\"<%DefaultSendText%>\"> <input type=\"submit\" name=\"Send\" value=\"Send\"></form></body></html>") },
		{ TEXT("current_mutators.htm"), FORM TEXT("<%SelectedTable%><%ChooseTable%><p><input type=\"submit\" name=\"SetMutes\" value=\"Set Selected Mutators\"></p>") END_FORM },
		{ TEXT("current_mutators_table.inc"), TEXT("<h1><%TableTitle%></h1><table><%TableRows%></table><br>") },
		{ TEXT("current_mutators_group.inc"), TEXT("<tr class=\"group\"><td colspan=\"2\"><%GroupName%></td></tr><tr><td><input type=\"radio\" name=\"<%GroupName%>\" value=\"None\"<%Checked%>> None</td><td></td></tr>") },
		{ TEXT("current_mutators_group_row.inc"), TEXT("<tr><td nowrap><input type=\"radio\" name=\"<%GroupName%>\" value=\"<%MutatorClass%>\"<%Checked%>> <%MutatorName%></td><td><%MutatorDesc%></td></tr>") },
		{ TEXT("current_bots.htm"), FORM TEXT("<p><select name=\"BotAction\"><option>Add</option><option>Remove</option></select> <input type=\"text\" name=\"addnum\" size=\"3\" maxlength=\"3\" value=\"1\"> bots <input type=\"submit\" name=\"addbotnum\" value=\"Accept\"></p>")
			TEXT("<p>By name: <input type=\"submit\" name=\"selectbots\" value=\"Accept\"<%DisabledBots%>></p><table><tr><td><%LeftBotTable%></td><td><%RightBotTable%></td></tr></table>") END_FORM },
		{ TEXT("current_bots_species.inc"), TEXT("<tr class=\"group\"><td colspan=\"3\"><%SpeciesName%></td></tr>") },
		{ TEXT("current_bots_species_group.inc"), TEXT("<table><%BotList%></table>") },
		{ TEXT("current_bots_row.inc"), TEXT("<tr><td colspan=\"3\"><input type=\"checkbox\" name=\"Bot<%BotIndex%>\" value=\"True\"<%DisabledBots%>> <%BotName%></td></tr>") },
		{ TEXT("current_bots_row_sel.inc"), TEXT("<tr><td><input type=\"hidden\" name=\"BotX<%BotIndex%>\" value=\"True\"><input type=\"checkbox\" name=\"Bot<%BotIndex%>\" value=\"True\" checked<%DisabledBots%>> <%BotName%></td><td style=\"background:<%BotColor%>\">&nbsp;</td><td><%BotTeamName%></td></tr>") },
		{ TEXT("defaults_menu.htm"), TEXT("<!-- #include file=\"menuheader.inc\" --><form method=\"post\" action=\"<%PostAction%>\" target=\"_parent\"><input type=\"hidden\" name=\"Page\" value=\"<%Page%>\"><input type=\"hidden\" name=\"Filter\" value=\"<%Filter%>\"><%GameTypeSelect%> <%GameTypeButton%></form>")
			TEXT("<%Content%><!-- #include file=\"menufooter.inc\" -->") },
		{ TEXT("defaults_menu_row.inc"), TEXT("<a href=\"<%URI%>\" target=\"_parent\"><%URIText%></a>") },
		{ TEXT("defaults_maps.htm"), FORM TEXT("<input type=\"hidden\" name=\"GameType\" value=\"<%GameType%>\"><p><select name=\"MapListNum\"><%MapListOptions%></select> <input type=\"submit\" name=\"View\" value=\"Load\"> <input type=\"text\" name=\"ListName\" maxlength=\"40\" value=\"<%MapListName%>\"> ")
			TEXT("<input type=\"submit\" name=\"Save\" value=\"Save\"> <input type=\"submit\" name=\"Use\" value=\"Use\"> <input type=\"submit\" name=\"New\" value=\"New\"> <input type=\"submit\" name=\"Delete\" value=\"Delete\"></p>")
			TEXT("<table><tr class=\"group\"><td>Not in the list</td><td></td><td>In the list</td></tr><tr><td><select name=\"ExcludeMapsSelect\" size=\"16\" multiple><%ExcludeMapsOptions%></select></td>")
			TEXT("<td><input type=\"submit\" name=\"MoveMap\" value=\"&gt;\"><br><input type=\"submit\" name=\"MoveMap\" value=\"&lt;\"><br><input type=\"submit\" name=\"MoveMap\" value=\"&gt;&gt;\"><br><input type=\"submit\" name=\"MoveMap\" value=\"&lt;&lt;\"></td>")
			TEXT("<td><select name=\"IncludeMapsSelect\" size=\"16\" multiple><%IncludeMapsOptions%></select></td></tr></table><p><input type=\"text\" name=\"MoveMapCount\" size=\"3\" maxlength=\"3\" value=\"1\"> <input type=\"submit\" name=\"MoveMap\" value=\"Up\"> ")
			TEXT("<input type=\"submit\" name=\"MoveMap\" value=\"Down\"> <input type=\"submit\" name=\"ShowSequence\" value=\"<%ShowSequence%>\"></p>") END_FORM },
		{ TEXT("defaults_rules.htm"), FORM TEXT("<input type=\"hidden\" name=\"GameType\" value=\"<%GameType%>\"><input type=\"hidden\" name=\"Filter\" value=\"<%Filter%>\"><table><%TableContent%></table><p><input type=\"submit\" name=\"Save\" value=\"<%SubmitValue%>\"> <input type=\"reset\" value=\"Reset\"></p><p class=\"help\">* for every kind of game</p>") END_FORM },
		{ TEXT("defaults_row.inc"), TEXT("<tr><td title=\"<%HintText%>\"><%DisplayText%> <%Mark%></td><%FormObject%></tr>") },
		{ TEXT("defaults_mark.inc"), TEXT("*") },
		{ TEXT("defaults_ippolicy.htm"), TEXT("<!-- #include file=\"header.inc\" --><table><%Policies%><tr><form method=\"post\" action=\"<%PostAction%>\"><td><input type=\"radio\" name=\"AcceptDeny\" value=\"ACCEPT\" checked> Accept<br><input type=\"radio\" name=\"AcceptDeny\" value=\"DENY\"> Deny</td>")
			TEXT("<td><input type=\"text\" name=\"IPMask\" size=\"15\" maxlength=\"25\"></td><td><input type=\"submit\" name=\"Update\" value=\"New\"></td></form></tr></table><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("defaults_ippolicy_row.inc"), TEXT("<tr><form method=\"post\" action=\"<%PostAction%>\"><td><%PolicyType%></td><td><%PolicyCell%></td><td><%UpdateButton%> <input type=\"submit\" name=\"Delete\" value=\"Delete\"></td></form></tr>") },
		{ TEXT("admins_menu.htm"), TEXT("<!-- #include file=\"menuheader.inc\" --><a href=\"<%UsersHomeURI%>\" target=\"main\">Home</a><a href=\"<%UserAccountURI%>\" target=\"main\">Your Account</a><br><a href=\"<%UsersAddURI%>\" target=\"main\">Add Users</a><a href=\"<%GroupsAddURI%>\" target=\"main\">Add Groups</a><br>")
			TEXT("<a href=\"<%UsersBrowseURI%>\" target=\"main\">Browse Users</a><a href=\"<%GroupsBrowseURI%>\" target=\"main\">Browse Groups</a><!-- #include file=\"menufooter.inc\" -->") },
		{ TEXT("admins_home.htm"), TEXT("<!-- #include file=\"header.inc\" --><p><%AdminName%></p><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("admins_account.htm"), FORM TEXT("<table><tr><td>Name</td><td><%NameValue%></td></tr><tr><td>New password</td><td><input type=\"password\" name=\"Password\" maxlength=\"64\" autocomplete=\"new-password\"></td></tr><tr><td>Privileges</td><td><%PrivTable%></td></tr></table><p><input type=\"submit\" name=\"edit\" value=\"<%SubmitValue%>\"></p>") END_FORM },
		{ TEXT("admins_priv_table.inc"), TEXT("<table><tr><%PrivilegeRows%></tr></table>") },
		{ TEXT("privs_header.inc"), TEXT("<div class=\"group\"><%Checkbox%> <%Text%></div>") },
		{ TEXT("privs_element.inc"), TEXT("<td nowrap><%Checkbox%> <%Text%></td>") },
		{ TEXT("users_browse.htm"), TEXT("<!-- #include file=\"header.inc\" --><table><%BrowseList%></table><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("users_row.inc"), TEXT("<tr><td><%Username%></td><td><%Privileges%></td><td><%Groups%></td><td><%Managed%></td><td><%Delete%></td></tr>") },
		{ TEXT("users_add.htm"), FORM USER_FIELDS TEXT("<tr><td>Group</td><td><select name=\"Usergroup\"><%Groups%></select></td></tr></table>") SUBMIT END_FORM },
		{ TEXT("users_edit.htm"), FORM USER_FIELDS TEXT("</table>") SUBMIT END_FORM },
		{ TEXT("users_groups.htm"), FORM TEXT("<input type=\"hidden\" name=\"edit\" value=\"<%NameValue%>\"><table><%GroupRows%></table><p><input type=\"submit\" name=\"submit\" value=\"Accept\"></p>") END_FORM },
		{ TEXT("users_groups_row.inc"), TEXT("<tr><td><input type=\"checkbox\" name=\"<%GroupName%>\" value=\"True\"<%Checked%>> <%GroupName%></td></tr>") },
		{ TEXT("groups_browse.htm"), TEXT("<!-- #include file=\"header.inc\" --><table><%BrowseList%></table><!-- #include file=\"footer.inc\" -->") },
		{ TEXT("groups_row.inc"), TEXT("<tr><td><%Groupname%></td><td><%Privileges%></td><td><%Gamesec%></td><td><%Delete%></td></tr>") },
		{ TEXT("groups_edit.htm"), FORM GROUP_FIELDS SUBMIT END_FORM },
	};
}

const TCHAR* GetOwnTemplate(const FString& Name)
{
	const FTemplate* const Its = Algo::FindByPredicate(Templates, [&Name](const FTemplate& T) { return Name.Equals(T.Name, ESearchCase::IgnoreCase); });
	return Its ? Its->Text : nullptr;
}
}
