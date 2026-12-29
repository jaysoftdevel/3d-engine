#pragma once
#include <cstddef>
#include <list>
#include <optional>

namespace rf::gfx::detail {
// The list contains resident meshes only. Touching a resident pins its
// bytes once per frame and moves it behind every eligible victim. Neither
// a pressure event nor a draw needs to enumerate the resident set.
class MeshResidency {
    using Order=std::list<unsigned>;
public:
    struct Ticket {
        std::optional<Order::iterator> cursor{};
        unsigned frame{};
    };
    void use(Ticket& ticket,unsigned id,unsigned frame,std::size_t bytes) {
        if (ticket.cursor && ticket.frame==frame) return;
        if (ticket.cursor) order_.splice(order_.end(),order_,*ticket.cursor);
        else ticket.cursor=order_.insert(order_.end(),id);
        if (frame!=current_) {
            current_=frame;
            pins_=0;
            pinnedBytes_=0;
        }
        ticket.frame=frame;
        ++pins_;
        pinnedBytes_+=bytes;
    }
    void remove(Ticket& ticket,std::size_t bytes) {
        if (!ticket.cursor) return;
        if (ticket.frame==current_) {
            --pins_;
            pinnedBytes_-=bytes;
        }
        order_.erase(*ticket.cursor);
        ticket.cursor.reset();
    }
    std::size_t size() const { return order_.size(); }
    std::optional<unsigned> oldest(unsigned frame) const {
        if (order_.empty() || (current_==frame && pins_==order_.size())) return {};
        return order_.front();
    }
    std::size_t pinned(unsigned frame) const { return frame==current_?pinnedBytes_:0u; }
private:
    Order order_;
    unsigned current_{};
    std::size_t pins_{},pinnedBytes_{};
};
} // namespace rf::gfx::detail
