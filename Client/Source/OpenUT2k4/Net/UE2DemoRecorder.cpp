#include "UE2DemoRecorder.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "UE2NetLog.h"
#include "../UScript/UScriptCore.h"

namespace UE2DemoRecorderLocal
{
	constexpr uint32 MaxPacketId = 16384;
	constexpr uint32 MaxChannels = 1023;
	constexpr uint32 MaxChSequence = 1024;
	constexpr uint32 MaxChType = 8;
	constexpr int32 MaxPacketBytes = 512;
	constexpr double FrameTime = 1.0 / 30.0; // (NetServerMaxTickRate)

	/** Calls that are for the one who plays, not for those who watch it later. */
	bool IsLeftOut(FName Function)
	{
		static const TSet<FName> Names = { TEXT("ClientTravel"), TEXT("ClientValidate"), TEXT("ClientCapBandwidth"), TEXT("ClientStopForceFeedback"), TEXT("ClientSetClassicView"),
			TEXT("ClientOpenMenu"), TEXT("ClientReplaceMenu"), TEXT("ClientCloseMenu"), TEXT("ClientReceiveLoginMenu"), TEXT("ClientNetworkMessage"), TEXT("AdminReply") };
		return Names.Contains(Function);
	}
}

using namespace UE2DemoRecorderLocal;

FString UE2Demo::MakeDate()
{
	const FDateTime Now = FDateTime::Now();
	static const TCHAR* const Days[] = { TEXT("Mon"), TEXT("Tue"), TEXT("Wed"), TEXT("Thu"), TEXT("Fri"), TEXT("Sat"), TEXT("Sun") };
	static const TCHAR* const Months[] = { TEXT("Jan"), TEXT("Feb"), TEXT("Mar"), TEXT("Apr"), TEXT("May"), TEXT("Jun"), TEXT("Jul"), TEXT("Aug"), TEXT("Sep"), TEXT("Oct"), TEXT("Nov"), TEXT("Dec") };
	return FString::Printf(TEXT("%s %s %2d %02d:%02d:%02d %d"), Days[int32(Now.GetDayOfWeek())], Months[Now.GetMonth() - 1], Now.GetDay(), Now.GetHour(), Now.GetMinute(),
		Now.GetSecond(), Now.GetYear());
}

FString UE2Demo::MakeFile(const FString& Name)
{
	FString Clean = FPaths::GetBaseFilename(Name.TrimStartAndEnd().TrimQuotes());
	Clean = FPaths::MakeValidFileName(Clean).Left(64);
	if (Clean.IsEmpty())
	{
		for (int32 i = 1; i < 10000 && (Clean.IsEmpty() || FPaths::FileExists(GetFolder() / Clean + Extension)); ++i)
		{
			Clean = FString::Printf(TEXT("Demo%d"), i);
		}
	}
	return GetFolder() / Clean + Extension;
}

// =================================================================================================
// Bunches and packets
// =================================================================================================

void FUE2DemoStream::Control(const FString& Text)
{
	FUE2BitWriter Data;
	Data.WriteString(Text);
	Bunch(0, 1, Data, !Sequences.Contains(0), false);
}

void FUE2DemoStream::Actor(int32 Channel, const FUE2BitWriter& Data, bool bOpen, bool bClose)
{
	Bunch(Channel, 2, Data, bOpen, bClose);
}

void FUE2DemoStream::Bunch(int32 Channel, uint8 Type, const FUE2BitWriter& Data, bool bOpen, bool bClose)
{
	FUE2BitWriter Head;
	Head.WriteBit(false);
	Head.WriteBit(bOpen || bClose);
	if (bOpen || bClose)
	{
		Head.WriteBit(bOpen);
		Head.WriteBit(bClose);
	}
	Head.WriteBit(true);
	Head.WriteInt(uint32(Channel), MaxChannels);
	Head.WriteInt(uint32(++Sequences.FindOrAdd(Channel)) & (MaxChSequence - 1), MaxChSequence);
	Head.WriteInt(Type, MaxChType);
	Head.WriteInt(uint32(Data.GetNumBits()), MaxPacketBytes * 8);
	const int64 Bits = Head.GetNumBits() + Data.GetNumBits();
	if (bPacket && Packet.GetNumBits() + Bits > MaxPacketBytes * 8 - 1)
	{
		Flush();
	}
	if (!bPacket)
	{
		Packet = FUE2BitWriter();
		Packet.WriteInt(uint32(PacketId++) & (MaxPacketId - 1), MaxPacketId);
		bPacket = true;
	}
	Packet.WriteBits(Head);
	Packet.WriteBits(Data);
}

void FUE2DemoStream::Flush()
{
	if (bPacket)
	{
		Packets.Add(Packet.GetPacketBytes());
		bPacket = false;
	}
}

void FUE2DemoStream::EndFrame(float DeltaSeconds)
{
	Flush();
	if (bBegun)
	{
		Writer.BeginFrame(DeltaSeconds);
	}
	bBegun = true; // (what comes before the first has no beginning of its own)
	for (const TArray<uint8>& P : Packets)
	{
		Writer.Packet(P.GetData(), P.Num());
	}
	Packets.Reset();
}

// =================================================================================================
// The recorder
// =================================================================================================

FUE2DemoRecorder::FUE2DemoRecorder(FUE2NetConnection& InConnection)
	: Connection(InConnection)
{
}

FUE2WireContext FUE2DemoRecorder::MakeContext()
{
	FUE2WireContext Ctx;
	Ctx.Map = &Connection.GetPackageMap();
	Ctx.ActorToChannel = [this](int32 Its) { return Known.Contains(Its) ? Its : 0; };
	Ctx.bWhole = true;
	return Ctx;
}

bool FUE2DemoRecorder::Start(const FString& InFile, const FString& Recorder, FString& OutError)
{
	const TMap<int32, FUE2NetActor>& Actors = Connection.GetActors();
	UE2Demo::FHeader Header;
	Header.Map = Connection.GetMapName();
	Header.GameClass = Connection.GetGameClass();
	Header.Client = 1;
	Header.Recorder = Recorder;
	Header.Date = UE2Demo::MakeDate();
	for (const TPair<int32, FUE2NetActor>& A : Actors)
	{
		if (const FUE2NetValue* const Goal = A.Value.Properties.Find(TEXT("GoalScore")))
		{
			Header.GoalScore = Goal->I;
		}
		if (const FUE2NetValue* const Time = A.Value.Properties.Find(TEXT("TimeLimit")))
		{
			Header.TimeLimit = Time->I;
		}
	}
	TArray<FString> Uses;
	for (const FUE2PackageInfo& P : Connection.GetPackageMap().GetList())
	{
		if (!P.bGuidMatch)
		{
			OutError = FString::Printf(TEXT("the package %s of this server is not known here"), *P.Name);
			return false; // (every number after it would mean something else)
		}
		const int32 Generation = FMath::Max(1, P.LocalGeneration > 0 ? FMath::Min(P.RemoteGeneration, P.LocalGeneration) : P.RemoteGeneration);
		Header.Packages.Add({ P.Name, P.Guid, Generation });
		Uses.Add(FString::Printf(TEXT("USES GUID=%s PKG=%s FLAGS=%u SIZE=%d GEN=%d FNAME=\"%s\""), *UE2GuidToString(P.Guid), *P.Name, P.PackageFlags, P.FileSize, Generation, *P.FileName));
	}
	File = InFile;
	if (!Stream.Open(File, Header))
	{
		OutError = FString::Printf(TEXT("%s cannot be written"), *File);
		return false;
	}
	for (const FString& Line : Uses)
	{
		Stream.Control(Line);
	}
	Stream.Control(FString::Printf(TEXT("WELCOME LEVEL=%s GAME= LONE=0 NETCLIENTDEMO TICKRATE=30"), *Header.Map));
	Stream.EndFrame(0.f);

	// what there is already, in the order it came; what refers to something that comes later is told once more at the end
	TArray<int32> Channels;
	Actors.GetKeys(Channels);
	Channels.Sort();
	const int32 Own = Connection.FindPlayerControllerChannel();
	if (Channels.Remove(Own))
	{
		Channels.Insert(Own, 0);
	}
	TArray<TPair<int32, FString>> Again;
	for (const int32 Its : Channels)
	{
		const FUE2NetActor& A = Actors.FindChecked(Its);
		if (A.bBroken || !A.NetCache)
		{
			continue;
		}
		Begin(A, true);
		if (Its == Own)
		{
			// (PlayerController.DemoClientSetHUD: the scripts' own way to tell it)
			if (FUSFunction* const F = Cache->FindFunction(TEXT("DemoClientSetHUD")); F && Connection.GetHUD().Num() > 0)
			{
				Function(F, Connection.GetHUD());
			}
		}
		for (const TPair<FString, FUE2NetValue>& P : A.Properties)
		{
			FString Name = P.Key;
			int32 Element = 0;
			if (int32 At = INDEX_NONE; Name.FindChar(TEXT('['), At))
			{
				Element = FCString::Atoi(*Name.Mid(At + 1));
				Name.LeftInline(At);
			}
			if (FUSProperty* const Prop = A.Class->FindPropertyByName(FName(*Name)))
			{
				Property(Prop, Element, P.Value);
				if (P.Value.Obj.Channel != 0 && !P.Value.Obj.IsStatic() && !Known.Contains(P.Value.Obj.Channel))
				{
					Again.Emplace(Its, P.Key);
				}
			}
		}
		End();
	}
	for (const TPair<int32, FString>& P : Again)
	{
		const FUE2NetActor& A = Actors.FindChecked(P.Key);
		Put(A, *P.Value, A.Properties.FindChecked(P.Value));
	}
	LastFrame = FPlatformTime::Seconds();
	Stream.EndFrame(0.f);
	UE_LOG(LogUE2Net, Log, TEXT("Recording a demo: %s (%d packages, %d actors)"), *File, Header.Packages.Num(), Known.Num());
	return true;
}

void FUE2DemoRecorder::WriteOpening(const FUE2NetActor& Actor, FUE2BitWriter& Out)
{
	UE2Codec::WriteObject(Out, Actor.Archetype, MakeContext());
	if (Actor.bStatic)
	{
		return;
	}
	// (where it is now, if it has moved since)
	FVector3f Place = Actor.SpawnLocation;
	if (const FUE2NetValue* const Moved = Actor.Properties.Find(TEXT("PawnPosition")))
	{
		for (const TPair<FName, FUE2NetValue>& M : Moved->Members)
		{
			if (M.Key == TEXT("Location"))
			{
				Place = M.Value.V;
			}
		}
	}
	else if (const FUE2NetValue* const Its = Actor.Properties.Find(TEXT("Location")))
	{
		Place = Its->V;
	}
	UE2Codec::WriteCompressedVector(Out, Place);
	FUSPropRef Turned;
	if (Turned.Resolve(Actor.Class, TEXT("bNetInitialRotation")) && Turned.Get<uint32>(Actor.Class->GetDefaultObject()))
	{
		UE2Codec::WriteCompressedRotator(Out, Actor.SpawnRotation);
	}
}

void FUE2DemoRecorder::Begin(const FUE2NetActor& Actor, bool bOpened)
{
	Channel = Actor.bBroken || !Actor.NetCache || (!bOpened && !Known.Contains(Actor.Channel)) ? 0 : Actor.Channel;
	Cache = Actor.NetCache;
	bOpening = bOpened;
	Bits = FUE2BitWriter();
	if (Channel && bOpened)
	{
		Known.Add(Channel);
		WriteOpening(Actor, Bits);
	}
}

void FUE2DemoRecorder::Field(const FUE2BitWriter& Data)
{
	if (Bits.GetNumBits() > 0 && Bits.GetNumBits() + Data.GetNumBits() > FUE2DemoStream::MaxBunchBits)
	{
		Stream.Actor(Channel, Bits, bOpening, false);
		bOpening = false;
		Bits = FUE2BitWriter();
	}
	Bits.WriteBits(Data);
}

void FUE2DemoRecorder::Property(FUSProperty* Property, int32 Element, const FUE2NetValue& Value)
{
	const int32 Index = Channel ? Cache->GetIndexOf(Property) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return;
	}
	FUE2BitWriter W;
	W.WriteInt(uint32(Index), uint32(Cache->GetMaxIndex()));
	if (Property->ArrayDim != 1)
	{
		W.WriteByte(uint8(Element));
	}
	if (UE2Codec::WriteProperty(W, Property, &Value, MakeContext()))
	{
		Field(W);
	}
}

void FUE2DemoRecorder::Function(FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
{
	const int32 Index = Channel && !IsLeftOut(Function->Name) ? Cache->GetIndexOf(Function) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return;
	}
	TArray<FUE2NetValue> Values;
	for (const FUSField* F = Function->Children; F && Values.Num() < 64; F = F->Next)
	{
		// (as they are declared; one that didn't come stays empty)
		const TPair<FName, FUE2NetValue>* const Its = Params.FindByPredicate([F](const TPair<FName, FUE2NetValue>& P) { return P.Key == F->Name; });
		Values.Add(Its ? Its->Value : FUE2NetValue());
	}
	FUE2BitWriter W;
	W.WriteInt(uint32(Index), uint32(Cache->GetMaxIndex()));
	if (UE2Codec::WriteFunctionParams(W, Function, Values, MakeContext()))
	{
		Field(W);
	}
}

void FUE2DemoRecorder::End()
{
	if (Channel && (bOpening || Bits.GetNumBits() > 0))
	{
		Stream.Actor(Channel, Bits, bOpening, false);
	}
	Channel = 0;
	bOpening = false;
	Bits = FUE2BitWriter();
}

void FUE2DemoRecorder::Closed(int32 Its)
{
	if (Known.Remove(Its))
	{
		Stream.Actor(Its, FUE2BitWriter(), false, true);
	}
}

void FUE2DemoRecorder::Put(const FUE2NetActor& Actor, const TCHAR* Name, const FUE2NetValue& Value)
{
	FString Key(Name);
	int32 Element = 0;
	if (int32 At = INDEX_NONE; Key.FindChar(TEXT('['), At))
	{
		Element = FCString::Atoi(*Key.Mid(At + 1));
		Key.LeftInline(At);
	}
	if (FUSProperty* const P = Actor.Class ? Actor.Class->FindPropertyByName(FName(*Key)) : nullptr)
	{
		Begin(Actor, false);
		Property(P, Element, Value);
		End();
	}
}

void FUE2DemoRecorder::Tick(double Now, const TFunction<void(FOwn&)>& GetOwn)
{
	if (Now - LastFrame < FrameTime)
	{
		return;
	}
	if (GetOwn)
	{
		FOwn Own;
		GetOwn(Own);
		const TMap<int32, FUE2NetActor>& Actors = Connection.GetActors();
		if (const FUE2NetActor* const PC = Actors.Find(Own.Controller); PC && (!bOwnSent || Own.View != Last.View || Own.Controller != Last.Controller))
		{
			Put(*PC, TEXT("Rotation"), UE2Codec::Rot(Own.View));
		}
		if (const FUE2NetActor* const Pawn = Actors.Find(Own.Pawn); Pawn && (!bOwnSent || Own.Pawn != Last.Pawn || Own.Location != Last.Location || Own.Rotation != Last.Rotation || Own.Velocity != Last.Velocity))
		{
			FUE2NetValue Place;
			Place.Kind = FUE2NetValue::EKind::Struct;
			Place.Members.Emplace(TEXT("Location"), UE2Codec::Vec(Own.Location));
			Place.Members.Emplace(TEXT("Rotation"), UE2Codec::Rot(Own.Rotation));
			Place.Members.Emplace(TEXT("Velocity"), UE2Codec::Vec(Own.Velocity));
			Put(*Pawn, TEXT("PawnPosition"), Place);
		}
		Last = Own;
		bOwnSent = true;
	}
	Stream.EndFrame(float(Now - LastFrame));
	LastFrame = Now;
}
