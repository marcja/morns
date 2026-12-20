//
// Created by ezra on 11/3/18.
//
// morns (ticket #119): copied from norns v2.9.4 crone/src/Commands.cpp; see
// Commands.h for the changes, and handlePending (bounded per block).

#include <iostream>

#include "Commands.h"
#include "MixerClient.h"
#include "SoftcutClient.h"

using namespace crone;

Commands Commands::mixerCommands;
Commands Commands::softcutCommands;

Commands::Commands() : q(COMMAND_Q_CAPACITY) {}

void Commands::post(Commands::Id id, float f) {
    CommandPacket p(id, -1, f);
    post(p);
}

void Commands::post(Commands::Id id, int i, float f) {
    CommandPacket p(id, i, f);
    post(p);
}

void Commands::post(Commands::Id id, int i, int j) {
    CommandPacket p(id, i, j);
    post(p);
}

void Commands::post(Commands::Id id, int i, int j, float f) {
    CommandPacket p(id, i, j, f);
    post(p);
}

void Commands::post(CommandPacket& p) {
    bool ok = q.try_enqueue(p);
    if (!ok) {
        std::cerr << " warning: failed to post a command (queue full, most likely)" << std::endl;
    }
}

void Commands::handlePending(MixerClient* client) {
    CommandPacket p;
    // morns: at most one queue's worth per block, so a producer posting
    // during the drain cannot keep the audio thread here (upstream: unbounded).
    for (int n = 0; n < COMMAND_Q_CAPACITY && q.try_dequeue(p); ++n) {
        client->handleCommand(&p);
    }
}

void Commands::handlePending(SoftcutClient* client) {
    CommandPacket p;
    // morns: bounded per block, as handlePending(MixerClient*) above.
    for (int n = 0; n < COMMAND_Q_CAPACITY && q.try_dequeue(p); ++n) {
        client->handleCommand(&p);
    }
}
