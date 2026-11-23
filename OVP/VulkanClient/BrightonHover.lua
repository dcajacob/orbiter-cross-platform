-- Licensed under the MIT License
-- Automated hover using the stock DeltaGlider's flight controls.
local dg = vessel.get_focusinterface()
local moon = oapi.get_objhandle('Moon')
assert(dg:get_surfaceref() == moon and dg:get_groundcontact(), 'Start on the lunar pad')
local pad = dg:get_altitude(1)
local group = dg:get_thrustergrouphandle(THGROUP.HOVER)
local thrust = 0
for i = 0, dg:get_groupthrustercount(group)-1 do
    thrust = thrust + dg:get_thrustermax0(dg:get_groupthruster(group, i))
end
local function clamp(x, lo, hi) return math.max(lo, math.min(hi, x)) end
local report = assert(io.open('brighton.csv', 'w'))
report:write('t,phase,height_above_pad_m,vertical_mps,hover,ground,longitude,latitude\n')
local airborne, settled, nextSample = false, nil, 0
dg:set_navmode(NAVMODE.HLEVEL, true)
while oapi.get_simtime() < 110 do
    local t = oapi.get_simtime()
    local h = dg:get_altitude(1) - pad
    local v = dg:get_groundspeedvector(REFFRAME.HORIZON).y
    local ground = dg:get_groundcontact()
    if h > 10 and not ground then airborne = true end
    local target = t < 34 and 40 or -0.5
    local speed = clamp(0.4 * (target-h), -3, 4)
    if target < 0 and h < 4 then speed = clamp(speed, -0.65, 0) end
    local level = clamp(dg:get_mass() * (1.62 + 1.4*(speed-v)) / thrust, 0, 1)
    if t < 3 or (airborne and ground and t > 34) then level = 0 end
    dg:set_thrustergrouplevel(group, level)
    local phase = t < 3 and 'pad' or t < 34 and (h > 38 and 'hover' or 'ascent') or 'descent'
    if airborne and ground and t > 34 then
        settled = settled or t
        phase = 'landed'
    else settled = nil end
    if t >= nextSample then
        local p = dg:get_equpos()
        report:write(string.format('%.3f,%s,%.4f,%.4f,%.4f,%d,%.9f,%.9f\n',
            t, phase, h, v, level, ground and 1 or 0, p.lng, p.lat))
        report:flush()
        nextSample = t + 0.2
    end
    if settled and t-settled >= 2 then
        dg:set_navmode(NAVMODE.HLEVEL, false)
        report:close()
        oapi.write_log('Brighton hover flight landed')
        return
    end
    proc.skip()
end
dg:set_thrustergrouplevel(group, 0)
report:close()
error('Brighton hover flight did not land')
