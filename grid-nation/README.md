# Grid Nation (prototype)

A single-file simulation of a country's economy growing from coastal fishing and trade,
up its rivers, into an industrial power grid. No build step: open `index.html` in a browser.

## Run

```bash
xdg-open index.html          # or open it in any browser
```

URL parameters:

- `?seed=12345` sets the map seed (the same seed always gives the same map and run).
- `?speed=16` sets the starting speed (1, 4, 16 or 64).
- `?hold=1` pauses at the start of phase 2 (handy for screenshots).
- `?ff=300` fast-forwards the run to 300 simulated seconds at load (testing).

Controls: Space pauses, `N` makes a new random map, the seed box and "New map" button
regenerate with a chosen seed, and the speed buttons set the playback rate.

## Phases

**Phase 1: pre-population (150 simulated seconds, about 3000 years).**

- Procedural continent: lobed land mass with ragged noise, ~40% land, coastline from the sea level.
- Rivers flow downhill over a depression-filled surface and accumulate into major rivers.
- Fishing villages start on the coast and bud along it; villages grow into trading ports.
- Inland lumber camps in big forests send timber to a coastal town, which becomes a shipyard.
- Population spreads up rivers, forming river towns.
- Ships unload at river-mouth warehouses, where a river goes from slow and deep to fast and shallow.
  Wagons carry the cargo inland.
- Ore and coal pockets are discovered when a town gets close. A water-powered works is then raised
  on the nearest rapids, which starts the industrial revolution.

**Phase 2: power grid (180 simulated seconds).**

- Coal plants go up at coal pockets; hydro dams go up at the strongest rapids on major rivers
  (choke points), alternating with coal.
- Transmission lines connect unpowered towns to the nearest powered node, one line at a time.
- Each connected group of towns and plants has a supply and a demand. Towns grow only into the
  spare capacity of their group (fast growth), and unconnected towns barely grow.
  Growth creates demand, which triggers more plants.

## Model simplifications

- Transmission lines have no capacity limit and no losses.
- Ships sail along a fixed path (sea mouth, then up the river); they are not routed on the sea.
- Demand is a flat 0.02 MW per person (0.05 for factories). Production and growth are not
  tuned for realism, so population grows large quickly once the grid is up.
- Plants are placed by simple rules (alternating coal and hydro), not by an optimiser.
