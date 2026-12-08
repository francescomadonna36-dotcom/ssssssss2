// Content for the skins preview and gallery.
// Images load from the live site. To host them locally, copy the /media folder
// next to index.html and change MEDIA to 'media/'.
window.MEDIA = 'https://robrunskinchanger.com/media/';

// Videos live in the project's /videos folder (local), not on MEDIA.
// Add more with: ['Title', 'videos/file.mp4', 'videos/poster.jpg']
window.VIDEOS = [
  ['ROB RUN gameplay', 'videos/runframe-1.mp4', 'videos/runframe-1.jpg'],
];

window.CLOUDS = [
  ['Sunset clouds', 'shots/clouds-1-en.png'],
  ['Turquoise sky', 'shots/clouds-2-en.png'],
  ['Blue sky', 'shots/clouds-3-en.png'],
  ['Pink clouds', 'shots/clouds-4-en.png'],
  ['Color picker', 'shots/clouds-color-picker.png'],
];

// Weapon families: [name, marks, paints]. Every mark shares the family's paints.
// Paint: [name, file in weapon-models/finishes/, unlock note (optional)]
window.WEAPONS = [
  ['JP-7', [1, 2, 3], [['Factory Paint', 'jp-7-s-0.19bf140d79'], ['Desert Paint', 'jp-7-s-2.84616967ab'], ['Gasoline Paint', 'jp-7-s-3.853c091345']]],
  ['DP-9', [1, 2], [['Factory Paint', 'dp-9-s-0.6255f14f89'], ['Prototype Paint', 'dp-9-s-5.8986d16c58'], ['Reckless Paint', 'dp-9-s-6.21b0513055'], ['Strike Paint', 'dp-9-s-7.02025d4fa4'], ['Makarov Paint', 'dp-9-s-8.ec937ba4ee'], ['DIY Paint', 'dp-9-s-9.2c3a06491b']]],
  ['KL-545', [1, 2, 3], [['Factory Paint', 'kl-545-s-0.e80313c09a'], ['Soviet Paint', 'kl-545-s-2.e2fd911c53'], ['Tropics Paint', 'kl-545-s-4.d94508af86'], ['Overseer Paint', 'kl-545-s-5.f09a50ddec'], ['Midas Paint', 'kl-545-s-9.0425f457e6'], ['Chameleon Paint', 'kl-545-s-12.4f83bd11f7', 'Store · 499 B-Coin as recorded on November 18'], ['Cuts Paint', 'kl-545-s-13.a4100956cc']]],
  ['LM 249', [2], [['Factory Paint', 'lmg-s-0.f6f53336a2']]],
  ['CB45', [1, 2, 3], [['Factory Paint', 'cb-45-s-0.104722c2d3'], ['Ambition Paint', 'cb-45-s-3.4be28c6a50']]],
  ['Harris 500', [1, 2, 3], [['Factory Paint', 'harris-500-s-0.00a8e446f8'], ['Pharaoh Paint', 'harris-500-s-4.374744aefb']]],
  ['AP Scalar', [1, 2, 3], [['Factory Paint', 'ap-scalar-s-0.6cad6fce60']]],
  ['DRM-14', [1, 2, 3], [['Factory Paint', 'drm-14-s-0.bbbf21d0be'], ['Cobra Paint', 'drm-14-s-2.cb6b812c40']]],
  ['LBR-44', [1, 2], [['Factory Paint', 'lbr-44-s-0.51feccadd1'], ['Atonement Paint', 'lbr-44-s-1.c37c8f1eab']]],
  ['MC-10', [1, 2, 3], [['Factory Paint', 'mc-10-s-0.e55df22f68'], ['Flash Paint', 'mc-10-s-3.3026c10592'], ['Prism Paint', 'mc-10-s-6.38f91b0b18'], ['Pungent Paint', 'mc-10-s-7.bd45ce53ff']]],
  ['ORDR-12', [1, 2, 3], [['Factory Paint', 'ordr-12-s-0.f2fb8881d9']]],
  ['PDW90', [1, 2, 3], [['Factory Paint', 'pdw-90-s-0.f2da40ba95'], ['Rhyme Paint', 'pdw-90-s-1.b7c5e2dd85']]],
  ['RC 5.56', [1, 2, 3], [['Factory Paint', 'rc-556-s-0.b44b37ce2f'], ['Acid Paint', 'rc-556-s-8.d9f7707fe3']]],
  ['SR Reaper', [1, 2, 3], [['Factory Paint', 'sr-reaper-s-0.e723d315d1'], ['Endurance Paint', 'sr-reaper-s-4.c1a34a33de']]],
  ['STAR-H', [1, 2, 3], [['Factory Paint', 'star-h-s-0.400d1f268d']]],
  ['TAG-12K', [1, 2, 3], [['Factory Paint', 'tag-12k-s-0.621f115d67'], ['Toxic Paint', 'tag-12k-s-1.8ed2f4632f'], ['Pathogen Paint', 'tag-12k-s-2.0814f7e7d5'], ['Quick Sand Paint', 'tag-12k-s-5.f8dc381f89']]],
  ['Vulture 50', [1, 2], [['Factory Paint', 'vulture-50-s-0.264e1c6744'], ['Laguna Paint', 'vulture-50-s-3.8785097573']]],
];

// Characters: [name, slug]. Thumb: characters/<slug>.png, full: characters/<slug>-realistic.png
window.CHARACTERS = [
  ['Classic Sporty', 'classic-sporty', '?v=win'], ['Bucks Sporty', 'bucks-sporty', '?v=win'],
  ['Rust Sporty', 'rust-sporty'], ['Smoke Sporty', 'smoke-sporty'], ['New Chapter', 'new-chapter'],
  ['Apex', 'apex'], ['Hornet Cook', 'hornet-cook'], ['Sky Cook', 'sky-cook'], ['Sea Cook', 'sea-cook'],
  ['Noise Street', 'noise-street'], ['Tone Street', 'tone-street'], ['Heat Street', 'heat-street'],
  ['Angle Street', 'angle-street'], ['Sinner', 'sinner'], ['Snow Cartel', 'snow-cartel'],
  ['Sea Cartel', 'sea-cartel'], ['Drive Retreat', 'drive-retreat'], ['Style Retreat', 'style-retreat'],
  ['Power', 'power'], ['Sports Jacket', 'sports-jacket'], ['Black Sports Jacket', 'black-sports'],
  ['Blue Sports Jacket', 'blue-sports'], ['Topless Prisoner', 'topless'], ['Covered Prisoner', 'covered'],
];

// Vehicles: [name, icon, skins]. Skin: [name, thumb, hd preview (or null), rarity]
const vs = (car, list) => list.map(([n, f, r]) => [n, 'vehicle-icons/skins/' + car + '-' + f + '.png', 'vehicle-icons/skins/' + car + '-' + f + '-hd.png', r]);
window.VEHICLES = [
  ['Buletti Soltempra', 'vehicle-icons/buletti_soltempra.webp', [
    ['Factory yellow', 'vehicle-icons/buletti-skins/1.png', 'vehicle-icons/buletti-skins/factory-yellow-hd.png', 'Common'],
    ['Factory black', 'vehicle-icons/buletti-skins/2.png', 'vehicle-icons/buletti-skins/factory-black-hd.png'],
    ['Factory blue', 'vehicle-icons/buletti-skins/3.png', 'vehicle-icons/buletti-skins/factory-blue-hd.png'],
    ['Factory gray', 'vehicle-icons/buletti-skins/4.png', 'vehicle-icons/buletti-skins/factory-gray-hd.png'],
    ['Factory green', 'vehicle-icons/buletti-skins/5.png', 'vehicle-icons/buletti-skins/factory-green-hd.png'],
    ['Factory purple', 'vehicle-icons/buletti-skins/6.png', 'vehicle-icons/buletti-skins/factory-purple-hd.png'],
    ['“Guide” tuning', 'vehicle-icons/buletti-skins/7.png', 'vehicle-icons/buletti-skins/conductor-tuning-hd.png', 'Legendary'],
  ]],
  ['Longhorn Wild', 'vehicle-icons/longhorn_wild.webp', vs('longhorn-wild', [
    ['Factory blue', 'factory-blue', 'Common'], ['Factory black', 'factory-black'], ['Factory gray', 'factory-gray'],
    ['Factory orange', 'factory-orange'], ['Factory light blue', 'factory-pale-blue'], ['Blood Line Tuning', 'blood-line-tuning', 'Legendary'],
  ])],
  ['Royal J', 'vehicle-icons/royal_j.webp', vs('royal-j', [
    ['Factory olive', 'factory-moss-green', 'Common'], ['Factory black', 'factory-black'], ['Factory blue', 'factory-blue'],
    ['Factory dark gray', 'factory-dark-gray'], ['Factory gray', 'factory-gray'], ['Factory pink', 'factory-pink'],
  ])],
  ['Longhorn Titan', 'vehicle-icons/longhorn_titan.webp', vs('longhorn-titan', [
    ['Factory orange', 'factory-orange', 'Common'], ['Factory black', 'factory-black'], ['Factory blue', 'factory-blue'],
    ['Factory red', 'factory-red'], ['Factory white', 'factory-white'], ['Ranger Tuning', 'ranger-tuning', 'Legendary'],
  ])],
  ['Royal E', 'vehicle-icons/royal_e.webp', vs('royal-e', [
    ['Factory white', 'factory-white', 'Common'], ['Factory black', 'factory-black'], ['Factory blue', 'factory-blue'],
    ['Factory dark gray', 'factory-dark-gray'], ['Factory green', 'factory-green'], ['Factory light gray', 'factory-light-gray'],
    ['Ingot Tuning', 'ingot-tuning', 'Epic'],
  ])],
  ['Fukurou Tensa', 'vehicle-icons/fukurou_tensa.webp', vs('fukurou-tensa', [
    ['Factory red', 'factory-red', 'Common'], ['Factory black', 'factory-black'], ['Factory blue', 'factory-blue'],
    ['Factory dark blue', 'factory-dark-blue'], ['Factory gray', 'factory-gray'], ['Factory orange', 'factory-orange'],
  ]).concat([['Street Kid Tuning', 'vehicle-icons/skins/fukurou-tensa-street-kid-tuning.png', null]])],
  ['Longhorn Van', 'vehicle-icons/longhorn_van.webp', vs('longhorn-van', [
    ['Factory blue', 'factory-blue', 'Common'], ['Factory black', 'factory-black'], ['Factory gray', 'factory-gray'],
    ['Factory red', 'factory-red'], ['Factory white', 'factory-white'], ['Journey Tuning', 'journey-tuning', 'Legendary'],
  ])],
  ['Romanov R8', 'vehicle-icons/romanov_r8.webp', vs('romanov-r8', [
    ['Blue', 'blue', 'Common'], ['Black', 'black'], ['Red', 'red'], ['White', 'white'],
  ])],
];

window.GALLERY = [
  ['Hangar', 'GIF · Official trailer', 'gifs/warehouse.gif', 'GIFs', 'GIF of a hangar shootout from the official ROB RUN trailer'],
  ['Coast', 'GIF · Official trailer', 'gifs/coast.gif', 'GIFs', 'GIF of a helicopter over the coast from the official ROB RUN trailer'],
  ['Loot', 'GIF · Official trailer', 'gifs/cash.gif', 'GIFs', 'GIF of cash bundles and a hallway sprint from the official ROB RUN trailer'],
  ['Bank', 'GIF · Official trailer', 'gifs/bank.gif', 'GIFs', 'GIF of the First National Bank entrance from the official ROB RUN trailer'],
  ['Parking lot', 'GIF · Official trailer', 'gifs/street.gif', 'GIFs', 'GIF of a player hiding near a parking lot from the official ROB RUN trailer'],
  ['Garage', 'Official website', 'official/site-1.jpg', 'Official website', 'Garage with cash and a Heat pickup'],
  ['Chase', 'Official website', 'official/site-2.jpg', 'Official website', 'Construction site chase'],
  ['Intersection', 'Official website', 'official/site-3.jpg', 'Official website', 'Shootout between cars'],
  ['Map', 'Official website', 'official/site-4.jpg', 'Official website', 'Map of Looty Bay and Highlands'],
  ['Jewelry store', 'Steam · Gameplay', 'shots/steam-01.jpg', 'Steam', 'Jewelry store robbery'],
  ['Emporium', 'Steam · Gameplay', 'shots/steam-02.jpg', 'Steam', 'Police outside the Emporium'],
  ['Prison', 'Steam · Gameplay', 'shots/steam-03.jpg', 'Steam', 'Prison block'],
  ['Warehouse', 'Steam · Gameplay', 'shots/steam-04.jpg', 'Steam', 'Garage with the game HUD'],
  ['Chase with HUD', 'Steam · Gameplay', 'shots/steam-06.jpg', 'Steam', 'Chase with an FPS counter'],
  ['Casino', 'Steam · Gameplay', 'shots/steam-07.jpg', 'Steam', 'Players in a casino'],
];

