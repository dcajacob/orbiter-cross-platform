local dg=vessel.get_interface('GL-01')
local f=assert(io.open('transit.csv','w'))
f:write('t,body,alt_ground_m,contact,status,lng,lat\n')
local last=-10000
while true do
 local t=oapi.get_simtime()
 if t-last >= (t>308675 and .25 or t>307000 and 10 or 120) then
  local p=dg:get_equpos()
  f:write(string.format('%.4f,%s,%.5f,%d,%d,%.9f,%.9f\n',t,oapi.get_objname(dg:get_surfaceref()),dg:get_altitude(1),dg:get_groundcontact() and 1 or 0,dg:get_flightstatus(),p.lng,p.lat));f:flush();last=t
 end
 if t>308765 then f:close();return end
 proc.skip()
end
