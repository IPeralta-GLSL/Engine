local t = 0

function update(dt)
    t = t + dt
    local x = math.sin(t) * 3.0
    engine.set_position("Box", x, 1.0, 0.0)
    if math.floor(t) % 5 == 0 and math.floor(t) ~= last then
        last = math.floor(t)
        engine.log("tick " .. last)
    end
end
