#pragma once

#include "StructUtils/InstancedStruct.h"
#include "GMASBoundQueueV2_Operations.h"
#include "GMCMovementUtilityComponent.h"
#include "GMASBoundQueueV2.generated.h"

class UGMC_MovementUtilityCmp;
class UGMCMovementComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnServerOperationAdded, int, OperationID, FInstancedStruct, OperationData);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnServerOperationForced, FInstancedStruct, OperationData);


USTRUCT()
struct FOperationDataCacheExpiration
{
	GENERATED_BODY()
	
	// Operation ID
	int OperationID = -1;

	// The GMC move # (GMCMoveCounter) when this operation was added
	int64 ModeAddedAt = -1;
};

/** A client activation awaiting its server confirmation (VEH-I-46 re-send). */
struct FGMASUnconfirmedActivation
{
	int32 OperationID = 0;
	FInstancedStruct Payload;
	int32 AbilityID = 0;          // the local instance this op began; 0 = did not begin here
	double OriginMoveTime = 0.;   // ActionTimer of the move that carried the original
	float Timeout = 2.f;          // that ability's ServerConfirmTimeout
	bool bClassified = false;     // decided at the end of the origin move's own live ticks
	bool bOneShot = false;        // began and ended inside its origin move
};

/** Where a client activation op first reached the server (VEH-I-46). */
struct FGMASSeenClientActivation
{
	int32 OperationID = 0;
	TWeakObjectPtr<const UObject> Owner;   // the controller whose client minted the op: each client numbers its own ops
	double MoveTime = 0.;
	bool bViaResend = false;   // the first arrival was a copy
	bool bDecided = false;     // the server has run its activation attempt (counted once)
};

USTRUCT()
struct  FGMASBoundQueueV2
{
	GENERATED_BODY()
	// Events
	FOnServerOperationAdded OnServerOperationAdded;
	FOnServerOperationForced OnServerOperationForced;

	UPROPERTY()
	UGMC_MovementUtilityCmp* GMCMovementComponent = nullptr;

	// Every time a GMC move is processed, this counter is incremented
	// Used to expire stale operation data
	int64 GMCMoveCounter = 0;
	TArray<FOperationDataCacheExpiration> OperationDataCacheExpiration;

	void ClearStaleOperationData();
	
	int NextOperationID = 0;
	
	// Get the next operation ID
	// Any positive ID is a server generated operation
	// Any negative ID is a client generated operation
	int GetNextOperationID()
	{
		if (GMCMovementComponent->GetNetMode() != NM_Client)
		{
			return ++NextOperationID;
		}
		return --NextOperationID;
	}

	// OperationID, OperationPayload
protected:
	TMap<int, FInstancedStruct> OperationPayloads;

public:
	// Accessors for OperationPayloads
	
	void RemovePayloadByID(const int OperationID)
	{
		if (OperationPayloads.Contains(OperationID))
		{
			OperationPayloads.Remove(OperationID);
		}
	}

	// Make a GetOperationByID
	FInstancedStruct GetPayloadByID(const int OperationID)
	{
		if (OperationPayloads.Contains(OperationID))
		{
			return OperationPayloads[OperationID];
		}
		return FInstancedStruct();
	}

	bool HasPayloadByID(const int OperationID) const
	{
		return OperationPayloads.Contains(OperationID);
	}

	int GetPayloadCount() const
	{
		return OperationPayloads.Num();
	}

	
	TArray<int> OperationQueue;
	
	// GMC
	void BindToGMC(UGMC_MovementUtilityCmp* MovementComponent);
	void GenPreLocalMoveExecution();
	void GenAncillaryTick(float DeltaTime);
	
	//// GMC Bound
	//
	// Operation Data used to actually process the operation
	// These are only ever sent via RPC from the server to the client then cached
	// GMC moves will access the caches instead of storing it all in moves
	int BI_OperationData;
	FInstancedStruct OperationData;

	// A copy of an unconfirmed client ability activation, re-sent on the moves after the one that carried it, so a
	// lost move does not lose the press. AlwaysCombineOverwrite: never changes move combining. Only the server reads it.
	// Bound last (BindResendSlot) so no other GMAS bind index moves.
	int BI_ResendOperationData = -1;
	FInstancedStruct ResendOperationData;
	//// End GMC Bound

	void BindResendSlot(UGMC_MovementUtilityCmp* MovementComponent);

	// Client (NM_Client) only: activations sent in OperationData whose server confirmation is still owed.
	// Transport bookkeeping, written outside replay only; nothing in the simulation reads it.
	TArray<FGMASUnconfirmedActivation> UnconfirmedActivations;
	uint32 ResendCursor = 0;

	// A client re-sends a copy for at most this long after its original's move (move time), so the server needs to remember
	// an op's first arrival only a little longer. Pruned by move time, not by count: a flood of refused presses (a fresh op
	// every move at 300 FPS) cannot push out a record whose copies are still coming. Not a floor on op IDs: a vehicle's
	// ability system numbers each new driver's ops from -1 again.
	static constexpr double ResendWindowSeconds = 2.0;
	static constexpr double SeenWindowSeconds = 3.0;
	// Server only: the move each standard client activation op first arrived on. An op is decided once, on that move.
	// Keyed by (controller, op ID): a new driver's client numbers its ops from -1 again, and the same player's late copy
	// after a seat swap or re-possess still matches its own record.
	TArray<FGMASSeenClientActivation> SeenClientActivations;
	int32 ResentActivationsAccepted = 0;   // first arrival came from the resend slot
	int32 ResentActivationsRefused = 0;    // and the server then did not begin it
	int32 DuplicateActivationsDropped = 0; // reads of a copy, or of a re-presented op, on a later move

	// The record of standard activation op OperationID if this server should process it on the move at MoveTime: unseen
	// (recorded now, bOutFirstSight) or first seen on this same move. Null: drop it. Records older than SeenWindowSeconds
	// before MoveTime are pruned first (Seen is in arrival order). Pure over Seen, so it can be truth-tabled.
	static FGMASSeenClientActivation* ShouldProcessClientActivation(TArray<FGMASSeenClientActivation>& Seen, const UObject* Owner,
		int32 OperationID, double MoveTime, bool bViaResend, bool& bOutFirstSight);

	void CacheOperationPayload(const int OperationID, const FInstancedStruct& Payload);
	
	// Wrappers for building instanced structs for each data type
	// Adds the Operation ID to the data and stores the payload in OperationPayloads
	template <typename T>
	int MakeOperationData(const T& Data)
	{
		static_assert(TIsDerivedFrom<T, FGMASBoundQueueV2OperationBaseData>::IsDerived, "T must be derived from FGMASBoundQueueV2BaseData");

		T BuiltData = Data;
		BuiltData.OperationID = GetNextOperationID();
		
		FInstancedStruct OutStruct;
		OutStruct.InitializeAs<T>(BuiltData);

		// Add to payload cache to reference it later
		CacheOperationPayload(BuiltData.OperationID, OutStruct);
		
		return BuiltData.OperationID;
	}

	// Operation types that the client can supply for the server to run
	// Treat these as unsafe client-supplied data
	TArray<UScriptStruct*> ValidClientInputOperationTypes = {
		FGMASBoundQueueV2AbilityActivationOperation::StaticStruct(),
		FGMASBoundQueueV2AcknowledgeOperation::StaticStruct(),
		FGMASBoundQueueV2BatchAcknowledgeOperation::StaticStruct(),
		FGMASBoundQueueV2ClientAuthAbilityActivationOperation::StaticStruct(),
		FGMASBoundQueueV2ClientAuthEffectOperation::StaticStruct(),
		FGMASBoundQueueV2ClientAuthRemoveEffectOperation::StaticStruct()
	};

	bool IsValidGMASOperation(const FInstancedStruct& Data) const;
	
	bool IsValidClientOperation(const FInstancedStruct& Data) const;

	// Queue a Client operation
	void QueueClientOperation(const int OperationID);

	// Queue a ServerAuth operation
	void QueueServerOperation(const int OperationID, const float Timeout = 1.0f);

	// Pure routing predicate: does a machine with these properties drain its own
	// ClientQueuedOperations in GenPreLocalMoveExecution? Static + bool-driven so
	// automation can truth-table it (the GMC IsLocallyControlled*ServerPawn helpers
	// are non-virtual and can't be mocked), mirroring
	// UGMC_AbilitySystemComponent::ShouldBypassServerOperationQueue.
	static bool WouldDrainClientQueueLocally(bool bIsClientNetMode, bool bIsStandaloneNetMode,
		bool bIsLocallyControlledListenServerPawn, bool bIsLocallyControlledDedicatedServerPawn);

	// Live-state wrapper over WouldDrainClientQueueLocally. True on machines where a
	// queued client op legitimately exists for up to one move between queueing (e.g.
	// QueueServerOperation's Client RPC self-executing on a standalone / listen host /
	// server-controlled pawn) and the next GenPreLocalMoveExecution pack.
	bool DrainsClientQueueLocally() const;
	
	bool CurrentOperationIsOfType(const UScriptStruct* T) const
	{
		return OperationData.GetScriptStruct() == T;
	}

	// Process a server operation that the client has sent an ack for
	void ServerAcknowledgeOperation(int ID);
	
	// Operations (referenced by ID to OperationPayloads) that the Client has queued
	// Key: Operation Id
	TArray<int> ClientQueuedOperations;

	// Operations that the server has sent to the client but haven't been acknowledged yet
	// If the client doesn't acknowledge the operation in time, the server will force it
	// Map: OperationId -> GracePeriod
	TMap<int, float> ServerQueuedBoundOperationsGracePeriods;

	// Transient flag set during batch dispatch in ProcessOperation. Suppresses
	// per-sub-op AckOp writes to OperationData (which is a single bound slot
	// that would race for the slot if N sub-ops each wrote their own ack).
	// The final FGMASBoundQueueV2BatchAcknowledgeOperation is written once at
	// the end of the batch, carrying every successfully-processed sub-op ID.
	bool bInBatchDispatch = false;

	// Runs checks on the current state of the queue and logs any issues found
	void CheckValidState() const;
};

// Operations
#pragma region Operations

#pragma endregion Operations
