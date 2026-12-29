#include "unlock/unlock_query.h"

#include <system_error>
#include <utility>

namespace peek {

UnlockQuery::~UnlockQuery() { Abandon(); }

bool UnlockQuery::Start(std::wstring path, Function function) {
    if (busy_ || !function) return false;
    if (thread_.joinable()) thread_.join();
    auto state = std::make_shared<State>();
    state_ = state;
    busy_ = true;
    try {
        thread_ = std::thread([state, path = std::move(path), function = std::move(function)] {
            UnlockQueryResult result;
            result.path = path;
            try {
                result = function(path);
                result.path = path;
            } catch (...) {
                result = {};
                result.path = path;
                result.error = L"Lock query failed.";
            }
            std::lock_guard lock(state->mutex);
            state->result = std::move(result);
            state->done = true;
        });
    } catch (const std::system_error&) {
        state_.reset();
        busy_ = false;
        return false;
    }
    return true;
}

bool UnlockQuery::TryTake(UnlockQueryResult& result) {
    if (!busy_ || !state_) return false;
    {
        std::lock_guard lock(state_->mutex);
        if (!state_->done) return false;
        result = std::move(state_->result);
    }
    if (thread_.joinable()) thread_.join();
    state_.reset();
    busy_ = false;
    return true;
}

void UnlockQuery::Abandon() {
    bool done = false;
    if (state_) {
        std::lock_guard lock(state_->mutex);
        done = state_->done;
    }
    state_.reset();
    busy_ = false;
    if (!thread_.joinable()) return;
    if (done) thread_.join();
    else thread_.detach();
}

} // namespace peek
