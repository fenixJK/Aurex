-- Dully176's Setup v3 Tad Alt 1 Pine Tree pattern, for its custom arrival point.
local steps = {}
return {
    configure = function(settings)
        steps = {{kind = 'press', key = 'primary', milliseconds = 70}}
        local reps = settings.repetitions or 1
        local function walk(tiles, direction, second)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, second = second, tool = true, settle_ms = 70}
        end
        for pass = 1, reps do
            walk(20, 'left')
            walk(1.5, 'right')
            walk(4, 'backward')
            if pass == reps then
                walk(3, 'forward', 'right')
                walk(3, 'forward', 'left')
                walk(3, 'backward', 'left')
                walk(3, 'backward', 'right')
            end
            walk(18.5, 'right')
            walk(32, 'forward')
            walk(2.5, 'backward')
            if pass == reps then
                walk(3, 'left')
                walk(3, 'backward')
                walk(3, 'right')
                walk(3, 'forward')
            end
            walk(3.5, 'left')
            walk(22.25, 'backward')
        end
        steps[#steps].settle_ms = 0
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
