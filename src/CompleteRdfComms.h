#ifndef MOD_COMPLETE_RDF_COMMS_H
#define MOD_COMPLETE_RDF_COMMS_H

#include "Define.h"
#include <string>
#include <string_view>
#include <vector>

class Player;

namespace CompleteRdf::Comms
{
    // True when `msg` carries the CompleteRDF addon envelope (`CRDF\t...`).
    bool Extract(uint32 language, std::string const& msg, std::string& body);

    void Send(Player* player, std::string_view command, std::string_view payload = {});
    void SendList(Player* player, std::string_view command, std::vector<std::string> const& entries);
    void SendError(Player* player, std::string_view text);
    void SendInfo(Player* player, std::string_view text);
}

#endif
