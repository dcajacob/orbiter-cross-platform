-- Observe stock vessel state only. All flight actions come from Wayland seat input.
local shuttle = vessel.get_interface('Atlantis')
local payload = vessel.get_interface('Carina')
local arm = shuttle:get_attachmenthandle(false, 1)
local socket = payload:get_attachmenthandle(true, 1)
local report = assert(io.open('rms.csv', 'w'))
report:write('time,focus,arm_mated,payload_mated,gap,tip_x,tip_y,tip_z,payload_x,payload_y,payload_z\n')
local last = -1
while true do
    local now = oapi.get_simtime()
    if now - last >= 0.095 then
        last = now
        local tip = shuttle:get_attachmentparams(arm)
        local fixture = payload:get_attachmentparams(socket)
        local pos = shuttle:global2local(payload:local2global(fixture))
        report:write(string.format('%.3f,%s,%d,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n',
            now, vessel.get_focusinterface():get_name(),
            shuttle:get_attachmentstatus(arm) == payload:get_handle() and 1 or 0,
            payload:get_attachmentstatus(socket) == shuttle:get_handle() and 1 or 0,
            vec.length(vec.sub(pos, tip)), tip.x, tip.y, tip.z, pos.x, pos.y, pos.z))
        report:flush()
    end
    proc.skip()
end
