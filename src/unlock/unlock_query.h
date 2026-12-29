#pragma once

#include "core/types.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace peek {

struct UnlockQueryResult {
    std::wstring path;
    std::wstring error;
    std::vector<LockOwner> owners;
};

// UI-thread owner for one background unlock query.
// The worker captures only shared state. It never calls back into the UI.
class UnlockQuery {
public:
    using Function = std::function<UnlockQueryResult(const std::wstring& path)>;

    UnlockQuery() = default;
    UnlockQuery(const UnlockQuery&) = delete;
    UnlockQuery& operator=(const UnlockQuery&) = delete;
    ~UnlockQuery();

    [[nodiscard]] bool Busy() const { return busy_; }
    bool Start(std::wstring path, Function function);
    bool TryTake(UnlockQueryResult& result);
    void Abandon();

private:
    struct State {
        std::mutex mutex;
        bool done{};
        UnlockQueryResult result;
    };

    std::shared_ptr<State> state_;
    std::thread thread_;
    bool busy_{};
};

} // namespace peek
