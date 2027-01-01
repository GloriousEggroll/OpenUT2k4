#pragma once

#include "CoreMinimal.h"

/**
 * UT2004's demo files (.demo4): a header (map, game, limits, who recorded it and when, the packages), and then the packets that a
 * server sends to a spectator, frame by frame. Read and written here; Docs/UE2Net.md "Demos" describes the layout.
 */
namespace UE2Demo
{
	struct FPackage
	{
		FString Name;
		FGuid Guid;
		int32 Generation = 1;
	};

	struct FHeader
	{
		FString Map;
		FString GameClass;
		int32 GoalScore = 0;
		int32 TimeLimit = 0;
		/** 1: recorded by a player of the game, 0: by its server */
		int32 Client = 1;
		FString Recorder;
		FString Date;
		TArray<FPackage> Packages;
	};

	constexpr const TCHAR* Extension = TEXT(".demo4");

	/** Where ours are recorded, and all that can be played (ours and those of the player's UT2004), newest first. */
	OPENUT2K4_API FString GetFolder();
	OPENUT2K4_API TArray<FString> FindAll();
	/** The file of a name as "demoplay" takes it, or empty */
	OPENUT2K4_API FString Find(const FString& Name);
	OPENUT2K4_API bool ReadHeader(const FString& File, FHeader& Out);

	class FReader
	{
	public:
		/** False: OutError says what is wrong with the file. */
		bool Open(const FString& File, FString& OutError);
		const FHeader& GetHeader() const { return Header; }

		/** The next packet that is due at Time (seconds from the beginning). False: none now. */
		bool Next(double Time, TArrayView<const uint8>& OutPacket);
		bool AtEnd() const { return At >= Data.Num(); }
		/** When the next one is due */
		double GetNextTime() const { return NextTime; }
		double GetLength() const { return Length; }

	private:
		bool Peek();

		FHeader Header;
		TArray64<uint8> Data;
		int64 At = 0;
		int32 Frame = -1;
		double NextTime = 0.0;
		double Length = 0.0;
	};

	class FWriter
	{
	public:
		~FWriter() { Close(); }
		bool Open(const FString& File, const FHeader& Header);
		bool IsOpen() const { return Ar.IsValid(); }
		/** A new frame, so many seconds after the last one */
		void BeginFrame(float DeltaSeconds);
		void Packet(const uint8* Bytes, int32 Num);
		void Close();

	private:
		void Entry(const uint8* Bytes, int32 Num);

		TUniquePtr<FArchive> Ar;
		int32 Frame = 0;
		float Delta = 0.f;
	};
}
