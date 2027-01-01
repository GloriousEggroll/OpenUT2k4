#pragma once

#include "CoreMinimal.h"
#include "UE2Demo.h"
#include "UE2NetBits.h"
#include "UE2NetConnection.h"
#include "UE2ServerCodec.h"

/** The bunches of a demo, one after the other and none ever lost: put into packets, and those into the file. */
class FUE2DemoStream
{
public:
	bool Open(const FString& File, const UE2Demo::FHeader& Header) { return Writer.Open(File, Header); }
	void Control(const FString& Text);
	/** Data of an actor's channel: at most MaxBunchBits */
	void Actor(int32 Channel, const FUE2BitWriter& Data, bool bOpen, bool bClose);
	/** Writes all since the last frame, which was so many seconds ago. */
	void EndFrame(float DeltaSeconds);
	void Close() { Writer.Close(); }

	void Bunch(int32 Channel, uint8 Type, const FUE2BitWriter& Data, bool bOpen, bool bClose);

	static constexpr int64 MaxBunchBits = 3600;

private:
	void Flush();

	UE2Demo::FWriter Writer;
	FUE2BitWriter Packet;
	TArray<TArray<uint8>> Packets;
	bool bPacket = false;
	bool bBegun = false;
	int32 PacketId = 0;
	TMap<int32, int32> Sequences;
};

namespace UE2Demo
{
	/** "demorec" without a name: the next free one of "Demo1", "Demo2" ... And a name as the player types it, as a file. */
	FString MakeFile(const FString& Name);
	/** Date as UT2004 writes it into its demos */
	FString MakeDate();
}

/**
 * Records what a server sends to us (UT2004's "demorec" of a player who has joined): the values as they arrive, in the form demos have
 * (vectors and rotators whole), and with them what the server doesn't send back: where the player's own figure is and looks.
 */
class FUE2DemoRecorder
{
public:
	/** What only we know of the player who records */
	struct FOwn
	{
		/** Channels of the controller and the figure (0: none now) */
		int32 Controller = 0;
		int32 Pawn = 0;
		FIntVector View = FIntVector::ZeroValue;
		FVector3f Location = FVector3f::ZeroVector;
		FVector3f Velocity = FVector3f::ZeroVector;
		FIntVector Rotation = FIntVector::ZeroValue;
	};

	FUE2DemoRecorder(FUE2NetConnection& InConnection);
	bool Start(const FString& File, const FString& Recorder, FString& OutError);
	/** Once every frame */
	void Tick(double Now, const TFunction<void(FOwn&)>& GetOwn);
	const FString& GetFile() const { return File; }

	// what one bunch of the server's has
	void Begin(const FUE2NetActor& Actor, bool bOpened);
	void Property(FUSProperty* Property, int32 Element, const FUE2NetValue& Value);
	void Function(FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);
	void End();
	void Closed(int32 Channel);

private:
	FUE2WireContext MakeContext();
	void WriteOpening(const FUE2NetActor& Actor, FUE2BitWriter& Out);
	void Field(const FUE2BitWriter& Data);
	void Put(const FUE2NetActor& Actor, const TCHAR* Name, const FUE2NetValue& Value);

	FUE2NetConnection& Connection;
	FUE2DemoStream Stream;
	FString File;
	/** The channels that the demo has */
	TSet<int32> Known;
	int32 Channel = 0;
	const FUE2ClassNetCache* Cache = nullptr;
	bool bOpening = false;
	FUE2BitWriter Bits;
	FOwn Last;
	bool bOwnSent = false;
	double LastFrame = 0.0;
};
