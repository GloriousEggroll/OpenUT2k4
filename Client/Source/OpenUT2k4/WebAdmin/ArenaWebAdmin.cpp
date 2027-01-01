#include "ArenaWebAdmin.h"
#include "ArenaWebAdminSite.h"

#include "../ArenaAdmin.h"
#include "../ArenaContent.h"
#include "../Net/UE2Server.h"
#include "../OpenUT2k4.h"
#include "../Server/ArenaDedicatedServer.h"
#include "../Server/ArenaServerConfig.h"
#include "Containers/Ticker.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Base64.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace ArenaWebAdmin
{
namespace
{
	/** UWeb.WebServer.MaxConnections, WebConnection.Timer */
	constexpr int32 MaxConnections = 30;
	constexpr double MaxSeconds = 30.0;
	constexpr int32 MaxHeaderBytes = 16 * 1024;
	constexpr int32 MaxBodyBytes = 128 * 1024;
	/** Wrong passwords from one address, then it has to wait. */
	constexpr int32 MaxFailures = 5;
	constexpr double WaitSeconds = 60.0;
	constexpr int32 MaxNotes = 100;

	struct FConnection
	{
		FSocket* Socket = nullptr;
		FString From;
		TArray<uint8> In, Out;
		int32 Sent = 0;
		double Since = 0.0;
		bool bAnswered = false;
	};
	struct FFailures
	{
		int32 Num = 0;
		double Until = 0.0;
	};

	FSocket* Listener = nullptr;
	FString ListensOn;
	/** When a game was last hosted here. */
	double LastHosted = 0.0;
	TArray<FConnection> Connections;
	TMap<FString, FFailures> Failures;
	FTSTicker::FDelegateHandle Ticker;
	TArray<FString> Notes;

	ISocketSubsystem* Sockets()
	{
		return ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	}

	void Close(FSocket*& Socket)
	{
		if (Socket)
		{
			Socket->Close();
			Sockets()->DestroySocket(Socket);
			Socket = nullptr;
		}
	}

	FString TextOf(const uint8* Data, int32 Num)
	{
		const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Data), Num);
		return FString(Text.Length(), Text.Get());
	}

	void Answer(FConnection& C, const FReply& Reply, const FString& More = FString(), bool bBody = true)
	{
		const TCHAR* const Reason = Reply.Code == 200 ? TEXT("OK") : Reply.Code == 302 ? TEXT("Document Moved") : Reply.Code == 400 ? TEXT("Bad Request") : Reply.Code == 401 ? TEXT("Unauthorized")
			: Reply.Code == 403 ? TEXT("Forbidden") : Reply.Code == 404 ? TEXT("Object Not Found") : Reply.Code == 405 ? TEXT("Method Not Allowed") : Reply.Code == 413 ? TEXT("Content Too Large") : TEXT("Too Many Requests");
		const FString Head = FString::Printf(TEXT("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: SAMEORIGIN\r\nReferrer-Policy: same-origin\r\n")
			TEXT("Content-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'none'; object-src 'none'; form-action 'self'; frame-ancestors 'self'\r\n%s%s\r\n"),
			Reply.Code, Reason, *Reply.Type, Reply.Body.Num(), Reply.Type.StartsWith(TEXT("image/")) ? TEXT("Cache-Control: max-age=86400\r\n") : TEXT("Cache-Control: no-store\r\n"), *More);
		const FTCHARToUTF8 Bytes(*Head);
		C.Out.Append(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length());
		if (bBody)
		{
			C.Out.Append(Reply.Body);
		}
		C.bAnswered = true;
	}

	void AnswerWith(FConnection& C, int32 Code, const TCHAR* Text, const FString& More = FString())
	{
		FReply Reply;
		Reply.Code = Code;
		Reply.Set(FString::Printf(TEXT("<title>%s</title><h1>%s</h1>"), Text, Text));
		Answer(C, Reply, More);
	}

	/** "http://host:port/..." -> "host:port" */
	FString HostOf(const FString& URL)
	{
		const int32 At = URL.Find(TEXT("://"));
		if (At < 0)
		{
			return FString();
		}
		FString Host = URL.Mid(At + 3);
		if (int32 Slash = INDEX_NONE; Host.FindChar(TEXT('/'), Slash))
		{
			Host.LeftInline(Slash);
		}
		return Host;
	}

	UWorld* FindWorld()
	{
		for (const FWorldContext& Context : GEngine ? GEngine->GetWorldContexts() : TIndirectArray<FWorldContext>())
		{
			if (UWorld* const World = Context.World(); World && World->IsGameWorld() && World->GetAuthGameMode())
			{
				return World;
			}
		}
		return nullptr;
	}

	/** One whole request, or nothing yet. */
	void Handle(FConnection& C)
	{
		int32 End = INDEX_NONE;
		for (int32 i = 0; i + 3 < C.In.Num(); ++i)
		{
			if (C.In[i] == '\r' && C.In[i + 1] == '\n' && C.In[i + 2] == '\r' && C.In[i + 3] == '\n')
			{
				End = i;
				break;
			}
		}
		if (End == INDEX_NONE)
		{
			if (C.In.Num() > MaxHeaderBytes)
			{
				AnswerWith(C, 413, TEXT("Content Too Large"));
			}
			return;
		}
		TArray<FString> Lines, First;
		TextOf(C.In.GetData(), End).ParseIntoArray(Lines, TEXT("\r\n"));
		if (Lines.Num() == 0 || Lines[0].ParseIntoArray(First, TEXT(" ")) != 3 || !First[2].StartsWith(TEXT("HTTP/1.")) || End > MaxHeaderBytes)
		{
			AnswerWith(C, 400, TEXT("Bad Request"));
			return;
		}
		TMap<FString, FString> Headers;
		for (int32 i = 1; i < Lines.Num(); ++i)
		{
			FString Name, Value;
			if (Lines[i].Split(TEXT(":"), &Name, &Value))
			{
				Headers.Add(Name.TrimStartAndEnd().ToLower(), Value.TrimStartAndEnd());
			}
		}
		FRequest Request;
		Request.bPost = First[0] == TEXT("POST");
		const bool bHead = First[0] == TEXT("HEAD");
		if (!Request.bPost && !bHead && First[0] != TEXT("GET"))
		{
			AnswerWith(C, 405, TEXT("Method Not Allowed"));
			return;
		}
		if (Request.bPost)
		{
			const FString Length = Headers.FindRef(TEXT("content-length"));
			const int32 Num = Length.IsNumeric() && Length.Len() < 9 ? FCString::Atoi(*Length) : -1;
			if (Num < 0 || Headers.Contains(TEXT("transfer-encoding")) || (Num > 0 && !Headers.FindRef(TEXT("content-type")).StartsWith(TEXT("application/x-www-form-urlencoded"), ESearchCase::IgnoreCase)))
			{
				AnswerWith(C, 400, TEXT("Bad Request"));
				return;
			}
			if (Num > MaxBodyBytes)
			{
				AnswerWith(C, 413, TEXT("Content Too Large"));
				return;
			}
			if (C.In.Num() < End + 4 + Num)
			{
				return; // (there is more to come)
			}
			FRequest::Decode(TextOf(C.In.GetData() + End + 4, Num), true, Request.Vars);
		}
		FString Path = First[1], Query;
		if (int32 At = INDEX_NONE; Path.FindChar(TEXT('?'), At))
		{
			Query = Path.Mid(At + 1);
			Path.LeftInline(At);
			FRequest::Decode(Query, false, Request.Vars);
		}

		if (Path.StartsWith(TEXT("/images/")))
		{
			FReply Reply;
			const FString Ext = FPaths::GetExtension(Path).ToLower();
			Reply.Type = Ext == TEXT("gif") ? TEXT("image/gif") : Ext == TEXT("png") ? TEXT("image/png") : Ext == TEXT("jpg") ? TEXT("image/jpeg") : TEXT("");
			if (Reply.Type.IsEmpty() || !ReadFile(Path.Mid(1), Reply.Body))
			{
				AnswerWith(C, 404, TEXT("404 File Not Found"));
				return;
			}
			Answer(C, Reply, FString(), !bHead);
			return;
		}
		if (!Path.StartsWith(TEXT("/ServerAdmin/")))
		{
			if (Path != TEXT("/") && Path != TEXT("/ServerAdmin"))
			{
				AnswerWith(C, 404, TEXT("404 File Not Found"));
				return;
			}
			AnswerWith(C, 302, TEXT("Object Moved"), TEXT("Location: /ServerAdmin/\r\n"));
			return;
		}
		Request.Page = Path.Mid(13);

		// (whoever guesses has to wait; so does everybody else behind the same address)
		const double Now = FPlatformTime::Seconds();
		if (const FFailures* const Bad = Failures.Find(C.From); Bad && Now < Bad->Until)
		{
			AnswerWith(C, 429, TEXT("Too Many Requests"), FString::Printf(TEXT("Retry-After: %d\r\n"), FMath::CeilToInt(Bad->Until - Now)));
			return;
		}
		TOptional<ArenaAdmin::FUser> User;
		FString Login = Headers.FindRef(TEXT("authorization")), Name, Password;
		if (Login.StartsWith(TEXT("Basic "), ESearchCase::IgnoreCase))
		{
			TArray<uint8> Plain;
			if (FBase64::Decode(Login.Mid(6).TrimStartAndEnd(), Plain) && TextOf(Plain.GetData(), Plain.Num()).Split(TEXT(":"), &Name, &Password))
			{
				User = ArenaAdmin::CheckLogin(Name, Password);
			}
			if (!User)
			{
				if (Failures.Num() > 1000)
				{
					Failures.Reset();
				}
				FFailures& Bad = Failures.FindOrAdd(C.From);
				if (++Bad.Num >= MaxFailures)
				{
					Bad.Num = 0;
					Bad.Until = Now + WaitSeconds;
				}
				UE_LOG(LogOpenUT2k4, Warning, TEXT("WebAdmin: wrong name or password from %s"), *C.From);
			}
		}
		if (!User)
		{
			AnswerWith(C, 401, TEXT("401 Unauthorized"), TEXT("WWW-Authenticate: Basic realm=\"UT Remote Admin Server\", charset=\"UTF-8\"\r\n"));
			return;
		}
		Failures.Remove(C.From);

		// Another web site can make the administrator's browser send something here, with the password it remembers. What changes something
		// therefore has to come from one of our own pages.
		if (Request.bPost || !Request.Get(TEXT("delete")).IsEmpty())
		{
			const FString Origin = Headers.FindRef(TEXT("origin")), Host = Headers.FindRef(TEXT("host"));
			const FString Source = HostOf(Origin.IsEmpty() ? Headers.FindRef(TEXT("referer")) : Origin);
			if (Host.IsEmpty() || !Source.Equals(Host, ESearchCase::IgnoreCase))
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("WebAdmin: refused a request of %s that doesn't come from its own page (%s)"), *C.From, *Source);
				AnswerWith(C, 403, TEXT("Forbidden"));
				return;
			}
			UE_LOG(LogOpenUT2k4, Log, TEXT("WebAdmin: %s (%s) changes %s"), *User->Name, *C.From, *Request.Page);
		}
		FReply Reply;
		FSite Site(FindWorld(), *User, Request);
		Site.Answer(Reply);
		Answer(C, Reply, FString(), !bHead);
	}

	bool Tick(float)
	{
		ISocketSubsystem* const SS = Sockets();
		const double Now = FPlatformTime::Seconds();
		if (ArenaDedicatedServer::IsServerMode() || ArenaHost::IsUE2Hosting())
		{
			LastHosted = Now;
		}
		else if (Now - LastHosted > 20.0)
		{
			Stop(); // the player has gone back to the menu
			return false;
		}
		bool bPending = false;
		while (Listener && Connections.Num() < MaxConnections && Listener->HasPendingConnection(bPending) && bPending)
		{
			const TSharedRef<FInternetAddr> Peer = SS->CreateInternetAddr();
			FSocket* const New = Listener->Accept(*Peer, TEXT("OpenUT2k4 web page"));
			if (!New)
			{
				break;
			}
			New->SetNonBlocking(true);
			FConnection& C = Connections.AddDefaulted_GetRef();
			C.Socket = New;
			C.From = Peer->ToString(false);
			C.Since = Now;
		}
		for (int32 i = Connections.Num() - 1; i >= 0; --i)
		{
			FConnection& C = Connections[i];
			bool bDone = Now - C.Since > MaxSeconds;
			if (!C.bAnswered && !bDone)
			{
				uint8 Buffer[8192];
				int32 Read = 0;
				bool bNew = false;
				while (C.In.Num() <= MaxHeaderBytes + MaxBodyBytes && C.Socket->Recv(Buffer, sizeof(Buffer), Read) && Read > 0)
				{
					C.In.Append(Buffer, Read);
					bNew = true;
				}
				if (bNew)
				{
					Handle(C);
				}
				else
				{
					bDone = C.Socket->GetConnectionState() != SCS_Connected;
				}
			}
			while (C.bAnswered && !bDone)
			{
				int32 Num = 0;
				if (!C.Socket->Send(C.Out.GetData() + C.Sent, C.Out.Num() - C.Sent, Num))
				{
					bDone = SS->GetLastErrorCode() != SE_EWOULDBLOCK;
					break;
				}
				C.Sent += Num;
				bDone = C.Sent >= C.Out.Num();
				if (Num <= 0)
				{
					break;
				}
			}
			if (bDone)
			{
				C.Socket->Shutdown(ESocketShutdownMode::Write);
				Close(C.Socket);
				Connections.RemoveAt(i);
			}
		}
		return true;
	}
}

bool IsRunning()
{
	return Listener != nullptr;
}

bool Start(const FString& Address, int32 Port)
{
	const FString Wanted = FString::Printf(TEXT("%s:%d"), Address.IsEmpty() ? TEXT("0.0.0.0") : *Address, Port);
	if (Listener && ListensOn == Wanted)
	{
		return true; // (it stays over the change of a map)
	}
	Stop();
	ISocketSubsystem* const SS = Sockets();
	const TSharedPtr<FInternetAddr> Addr = SS && Port > 0 && Port < 65536 ? SS->GetAddressFromString(Address.IsEmpty() ? TEXT("0.0.0.0") : Address) : nullptr;
	if (!Addr) // (IsValid would refuse 0.0.0.0)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("WebAdmin: %s is not an address"), *Wanted);
		return false;
	}
	Addr->SetPort(Port);
	Listener = SS->CreateSocket(NAME_Stream, TEXT("OpenUT2k4 web page"), Addr->GetProtocolType());
	if (!Listener || !Listener->SetReuseAddr(true) || !Listener->Bind(*Addr) || !Listener->Listen(16))
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("WebAdmin: could not listen on %s (is the port in use, or below 1024?)"), *Wanted);
		Close(Listener);
		return false;
	}
	Listener->SetNonBlocking(true);
	ListensOn = Wanted;
	LastHosted = FPlatformTime::Seconds();
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick));
	UE_LOG(LogOpenUT2k4, Display, TEXT("WebAdmin: http://%s/ServerAdmin/ (%s)"), *Wanted, GetFolder().IsEmpty() ? TEXT("our own pages: no Web folder in the UT2004 install") : *GetFolder());
	return true;
}

void Stop()
{
	if (Listener)
	{
		FTSTicker::GetCoreTicker().RemoveTicker(Ticker);
		for (FConnection& C : Connections)
		{
			Close(C.Socket);
		}
		Connections.Reset();
		Failures.Reset();
		Notes.Reset();
		Close(Listener);
		ListensOn.Reset();
	}
}

void Note(const FString& Text)
{
	if (Listener && !Text.IsEmpty())
	{
		if (Notes.Num() >= MaxNotes)
		{
			Notes.RemoveAt(0);
		}
		Notes.Add(Text);
	}
}

const TArray<FString>& GetNotes()
{
	return Notes;
}

FString GetFolder()
{
	static const FString Folder = []()
	{
		FString Install;
		if (ArenaDedicatedServer::IsServerMode())
		{
			Install = ArenaDedicatedServer::GetConfig().UT2004Dir;
		}
		Install = Install.IsEmpty() ? ArenaContent::FindUT2004Install() : Install;
		const FString Web = Install / TEXT("Web");
		return !Install.IsEmpty() && IFileManager::Get().FileExists(*(Web / TEXT("ServerAdmin/header.inc"))) ? Web : FString();
	}();
	return Folder;
}

bool ReadFile(const FString& Name, TArray<uint8>& Out)
{
	// letters, digits, "_-./" and no way up: nothing but what lies in the folder
	for (const TCHAR C : Name)
	{
		if (!((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '_' || C == '-' || C == '.' || C == '/'))
		{
			return false;
		}
	}
	if (Name.Contains(TEXT("..")) || Name.Contains(TEXT("//")) || Name.StartsWith(TEXT("/")) || GetFolder().IsEmpty())
	{
		return false;
	}
	const FString File = GetFolder() / Name;
	return IFileManager::Get().FileSize(*File) < 1024 * 1024 && FFileHelper::LoadFileToArray(Out, *File, FILEREAD_Silent);
}

FString FRequest::Get(const TCHAR* Name, const FString& Default) const
{
	const FVar* const Its = Vars.FindByPredicate([Name](const FVar& V) { return V.Name.Equals(Name, ESearchCase::IgnoreCase); });
	return Its && !Its->Value.IsEmpty() ? Its->Value : Default;
}

FString FRequest::Sent(const TCHAR* Name) const
{
	const FVar* const Its = Vars.FindByPredicate([Name](const FVar& V) { return V.bForm && V.Name.Equals(Name, ESearchCase::IgnoreCase); });
	return Its ? Its->Value : FString();
}

TArray<FString> FRequest::GetAll(const TCHAR* Name) const
{
	TArray<FString> Out;
	for (const FVar& V : Vars)
	{
		if (V.bForm && V.Name.Equals(Name, ESearchCase::IgnoreCase))
		{
			Out.Add(V.Value);
		}
	}
	return Out;
}

void FRequest::Decode(const FString& Text, bool bForm, TArray<FVar>& Out)
{
	// (WebRequest.DecodeFormData: "?" parts two of them as well)
	TArray<FString> Parts;
	const TCHAR* const Marks[] = { TEXT("&"), TEXT("?") };
	Text.ParseIntoArray(Parts, Marks, bForm ? 1 : 2);
	for (const FString& Part : Parts)
	{
		if (Out.Num() >= 2000)
		{
			break;
		}
		FString Name = Part, Value;
		Part.Split(TEXT("="), &Name, &Value);
		const auto Plain = [](const FString& Coded)
		{
			TArray<uint8> Bytes;
			for (int32 i = 0; i < Coded.Len(); ++i)
			{
				const TCHAR C = Coded[i];
				if (C == TEXT('%') && i + 2 < Coded.Len() && FChar::IsHexDigit(Coded[i + 1]) && FChar::IsHexDigit(Coded[i + 2]))
				{
					Bytes.Add(uint8(FParse::HexDigit(Coded[i + 1]) * 16 + FParse::HexDigit(Coded[i + 2])));
					i += 2;
				}
				else
				{
					const FTCHARToUTF8 One(*FString::Chr(C == TEXT('+') ? TEXT(' ') : C));
					Bytes.Append(reinterpret_cast<const uint8*>(One.Get()), One.Length());
				}
			}
			FString Done = TextOf(Bytes.GetData(), Bytes.Num());
			Done.ReplaceInline(TEXT("\r"), TEXT(""));
			Done.ReplaceInline(TEXT("\n"), TEXT(" "));
			return Done.Left(1024);
		};
		if (!Name.IsEmpty())
		{
			Out.Add({ Plain(Name), Plain(Value), bForm });
		}
	}
}

void FReply::Set(const FString& Text)
{
	const FTCHARToUTF8 Bytes(*Text);
	Body.Reset();
	Body.Append(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length());
}
}
