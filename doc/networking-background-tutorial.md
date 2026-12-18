# Networking Background: A Tutorial

This tutorial explains the basic building blocks of local and Internet networking:
hubs, bridges, switches, routers and gateways; collision and broadcast domains;
ports and uplinks; ARP; VLANs; and the full journey of a packet from a PC to a
website.

A useful habit throughout: for every term, ask two questions.

1. **At which OSI layer does it work?**
2. **What problem does it solve?**

---

## Table of Contents

1. [Network Devices](#1-network-devices)
2. [Collision Domain vs. Broadcast Domain](#2-collision-domain-vs-broadcast-domain)
3. [How a Switch Works](#3-how-a-switch-works)
4. [What "Port" Means](#4-what-port-means)
5. [Bridge vs. Switch](#5-bridge-vs-switch)
6. [Connecting Multiple Switches](#6-connecting-multiple-switches)
7. [Uplinks and Downlinks](#7-uplinks-and-downlinks)
8. [ARP: Address Resolution Protocol](#8-arp-address-resolution-protocol)
9. [VLAN: Virtual LAN](#9-vlan-virtual-lan)
10. [A Packet's Journey: From Your PC to a Website](#10-a-packets-journey-from-your-pc-to-a-website)
11. [Why These Terms Often Seem Confusing](#11-why-these-terms-often-seem-confusing)
12. [Next Steps](#12-next-steps)

---

## 1. Network Devices

The devices differ mainly in **which OSI layer they work at** and **how they
decide where to send traffic**.

### Hub (Layer 1, Physical)

- A multi-port repeater: every signal received on one port is copied to **all**
  other ports.
- It does not inspect any addresses.
- All ports share one collision domain and one pool of bandwidth.
- A hub *can* build a working LAN, but with serious limits:
  - **Shared bandwidth:** five active PCs on a 100 Mbps hub each get roughly
    one fifth of it.
  - **Half-duplex only:** a device can send or receive, not both at once.
  - **Collisions:** handled by CSMA/CD; performance collapses as traffic grows.
  - **No privacy:** every device sees every frame.
  - **Speed:** 10/100 Mbps at most; Gigabit Ethernet effectively requires switching.
- Today hubs are obsolete. Their old use for packet capture has been replaced by
  switch port mirroring (SPAN) or network TAPs.

### Switch (Layer 2, Data Link)

- Learns which MAC address is on which port and stores this in a **MAC address
  table**.
- Forwards each frame **only** to the port where the destination lives. It floods
  only broadcasts and frames for unknown destinations.
- Each port is its own collision domain and can run full-duplex.
- All ports are still one broadcast domain, unless VLANs are used.
- Layer 3 switches can also route.

### Bridge (Layer 2, Data Link)

- Connects network segments and forwards or filters frames by MAC address.
- Functionally the same as a switch, with few ports. **A switch is a multi-port
  bridge** (see [Section 5](#5-bridge-vs-switch)).
- Splits collision domains, but not broadcast domains.
- Modern uses: software bridges (Linux `br0`, Docker `docker0`, "bridged mode"
  in VMs) and wireless bridges.

### Router (Layer 3, Network)

- Forwards packets **between different networks/subnets** using IP addresses
  and a routing table. The table can be static or built by protocols such as
  OSPF or BGP.
- Splits broadcast domains: broadcasts do not cross a router.
- Often also does NAT, firewalling and DHCP.
- Example: a home router connects the LAN (`192.168.x.x`) to the ISP.

### Gateway (a role, Layers 3–7)

- A general term for the entry/exit point between networks. It may also
  translate between different protocols, for example a VoIP-to-PSTN gateway,
  an email gateway or an API gateway.
- In everyday IP networking, the **default gateway** is the router address a host
  sends traffic to when the destination is not on its local subnet.
- Every router acting as an exit is a gateway, but not every gateway is just a
  router.

### Comparison

| Device  | OSI Layer | Forwards based on            | Splits collision domain | Splits broadcast domain |
|---------|-----------|------------------------------|-------------------------|-------------------------|
| Hub     | 1         | Nothing (repeats to all)     | No                      | No                      |
| Bridge  | 2         | MAC address                  | Yes                     | No                      |
| Switch  | 2 (or 3)  | MAC address                  | Yes (per port)          | No (unless VLANs)       |
| Router  | 3         | IP address                   | Yes                     | Yes                     |
| Gateway | 3–7       | Protocol/address translation | Yes                     | Yes                     |

### Analogy

- **Hub:** someone shouting a message to the whole room.
- **Switch/Bridge:** a receptionist delivering it to the right desk in the building.
- **Router:** the postal service moving mail between buildings and cities.
- **Gateway:** a customs office or translator at the border between systems.

---

## 2. Collision Domain vs. Broadcast Domain

The two terms describe **how far certain traffic spreads**. They refer to two
different kinds of traffic.

### Collision Domain

A collision domain is the group of devices sharing one medium, so only one can
transmit at a time. If two transmit simultaneously, their signals collide and
both must retry.

```
        HUB  (one collision domain)
   ┌────┬────┬────┐
  PC1  PC2  PC3  PC4
```

**Splitting** the collision domain means putting a device in between that gives
each port its own medium. The device stores and forwards frames instead of
repeating electrical signals.

```
       SWITCH  (four collision domains)
   ┌────┬────┬────┐
  PC1  PC2  PC3  PC4
```

With full-duplex links, collisions cannot happen at all. PC1→PC2 and PC3→PC4
can run at full speed simultaneously.

- Hub: does **not** split it.
- Bridge, switch, router: **do** split it.

Since almost every link today is a full-duplex switch port, collisions are
mostly history. The concept mainly explains why hubs were replaced.

### Broadcast Domain

A broadcast domain is the group of devices that receive a broadcast frame
(destination MAC `FF:FF:FF:FF:FF:FF`) sent by any one of them. In practice it
means **one LAN / one subnet**.

Broadcasts are needed for things like:

- **ARP:** "Who has 192.168.1.1?"
- **DHCP:** "Is there a DHCP server out there?"

A switch must flood broadcasts to all ports.

```
                 ROUTER
             /            \
       SWITCH A           SWITCH B
      /   |   \          /   |   \
   PC1   PC2   PC3    PC4   PC5   PC6
   └─ broadcast ─┘    └─ broadcast ─┘
       domain 1           domain 2
    192.168.1.0/24     192.168.2.0/24
```

**Splitting** the broadcast domain means stopping broadcasts from spreading.
Only Layer 3 devices (routers) do this, or VLANs.

Reasons to split:

- **Performance:** with thousands of hosts, broadcast traffic adds up, and every
  host must process every broadcast.
- **Broadcast storms:** a loop or faulty device can flood the whole domain.
- **Security:** isolate groups such as departments or guests.

### Side by Side

|                      | Collision domain                            | Broadcast domain                       |
|----------------------|---------------------------------------------|----------------------------------------|
| Question it answers  | Who competes for the wire at the same time? | Who hears a "message to everyone"?     |
| Layer                | 1 (physical signals)                        | 2 (broadcast frames)                   |
| Problem when too big | Collisions, shared bandwidth                | Broadcast flooding, storms             |
| Split by             | Bridge, switch, router                      | Router (or VLANs)                      |
| Not split by         | Hub                                         | Hub, bridge, switch                    |

### Analogy

- **Collision domain:** a single walkie-talkie channel. Only one person can talk
  at a time. A switch gives each person a private phone line instead.
- **Broadcast domain:** a building's PA system. An announcement reaches everyone
  in the building, but not the next building. The router is the wall between
  buildings.

A switch removes the walkie-talkie problem but still shares one PA system. A
router gives each building its own PA system.

---

## 3. How a Switch Works

With a switch, PCs do **not** share a medium. Each PC has its own cable to a
switch port, and all communication passes through the switch.

```
PC1 ──cable 1──► [port 1]  SWITCH  [port 3] ──cable 3──► PC3
                    │                  ▲
                    └── looks up MAC ──┘
                       table, forwards
```

1. PC1 sends a frame on its own cable. Only the switch is at the other end.
2. The switch checks the destination MAC in its MAC table and finds it on port 3.
3. The switch sends the frame out port 3 only.

PC2 and PC4 never see the frame.

### Why There Are No Collisions

- Each cable is a **point-to-point** link with exactly two devices: the PC and
  the switch port.
- **Full-duplex** provides separate send and receive paths, so both ends can
  transmit at once.
- Many pairs can talk in parallel, each at full link speed.

### What Is Still Shared

- **Switching fabric:** the internal path frames take inside the switch. It is
  built with enough capacity (non-blocking) for all ports at full speed.
- **Output ports:** if PC1 and PC2 both send to PC3 at the same moment, port 3
  cannot send both at once. The switch **buffers** one frame and sends it right
  after the other. If buffers overflow, frames are dropped. This is
  **congestion**, not collision.

### Hub vs. Switch

```
HUB: one shared medium          SWITCH: private links

PC1 ─┐                          PC1 ═══╗
PC2 ─┼── (same signal           PC2 ═══╬══ switch forwards
PC3 ─┤    to everyone)          PC3 ═══╣   frame by frame
PC4 ─┘                          PC4 ═══╝
```

The exception is broadcasts: the switch copies them out every port. That is why
a switch splits collision domains but not broadcast domains.

---

## 4. What "Port" Means

In the context of hubs, switches and collision domains, a **port** is a
**physical network interface**: the socket where a cable plugs in, usually RJ45
for Ethernet.

```
┌──────────────────────────────────────────┐
│ SWITCH                                   │
│  [1] [2] [3] [4] [5] [6] [7] [8]         │  ← ports
└──────────────────────────────────────────┘
   │   │   │
  PC1 PC2 PC3
```

Behind each socket is its own interface circuitry, which:

- sends and receives signals on that cable,
- negotiates speed (10/100/1000 Mbps) and duplex mode,
- passes frames to and from the switch's internal logic.

"Each port has its own medium" means each port, its cable and the one device on
the other end form a separate link:

```
port 1 ── cable ── PC1     ← link 1 (own collision domain)
port 2 ── cable ── PC2     ← link 2 (own collision domain)
port 3 ── cable ── PC3     ← link 3 (own collision domain)
```

A PC also has a port: its NIC (network interface card).

Other physical ports:

- **SFP ports:** slots for fiber or high-speed modules.
- **Uplink ports:** connect to another switch or a router.
- **Wireless:** an access point's radio interface plays a similar role.

### Physical Port vs. TCP/UDP Port

"Port" has a second, unrelated meaning in networking:

|                | Physical port (switch port)  | TCP/UDP port                          |
|----------------|------------------------------|---------------------------------------|
| What it is     | Hardware socket + interface  | A number in a packet header           |
| Layer          | 1–2                          | 4 (Transport)                         |
| Identifies     | Which cable/link             | Which application/service on a host   |
| Examples       | Switch port 1–48, `Gi0/1`    | 80 (HTTP), 443 (HTTPS), 22 (SSH)      |
| Tangible?      | Yes                          | No, purely logical                    |

Example: a web server is plugged into switch **port 5** (physical) and serves
websites on **TCP port 443** (logical).

---

## 5. Bridge vs. Switch

### Technically the Same Function

Both are Layer 2 devices that:

- learn MAC addresses,
- forward or filter frames by destination MAC,
- flood broadcasts and unknown destinations,
- split collision domains but not broadcast domains.

The IEEE standard (802.1D) calls both of them **MAC bridges**. A switch is
simply a multi-port bridge.

### Why They Seem Different

**Bridges** come from the 1980s, when LANs were shared segments (one coax cable,
or a hub with many PCs). A bridge sat between two busy segments:

```
[PC][PC][PC]──hub A──BRIDGE──hub B──[PC][PC][PC]
   segment 1          (2 ports)        segment 2
```

It kept local traffic on its own side and forwarded only frames that needed to
cross. With 2–4 ports, it looked like a connector between LANs.

**Switches** arrived in the 1990s, when hardware (ASICs) made bridges with 24 or
48 ports cheap. Every PC could get its own port, making each "segment" a single
device:

```
[PC] [PC] [PC] [PC]
  \    |    |   /
     SWITCH        ← each port = its own segment
```

The function was the same, but now it was the device that *forms* the LAN.

**Important:** in both cases the result is **one LAN**: one broadcast domain and
one IP subnet. A bridge does not connect separate LANs. The segments it joins
become one larger LAN. Connecting truly separate networks is the router's job.

### Why Bridges Were Introduced

Splitting collision domains was one benefit, but early Ethernet had several
problems that bridges solved at once:

- **Too much traffic:** MAC learning and filtering kept local traffic local.
  This was the main benefit.
- **Collisions:** each side became its own collision domain.
- **Distance and device limits:** a bridge extended a LAN beyond the limits of
  one segment.
- **Different media:** some bridges joined different LAN types, for example
  Ethernet and Token Ring.

### Timeline

| Period       | Device                                  | Characteristics                                   |
|--------------|-----------------------------------------|---------------------------------------------------|
| 1980s        | **Bridge** (DEC was an early vendor)    | 2–4 ports, software forwarding (CPU), slow        |
| 1985         | **Spanning Tree Protocol** (R. Perlman) | Loop prevention for bridges                       |
| Early 1990s  | **Switch** appears (Kalpana, 1990)      | Many ports, hardware forwarding (ASICs), wire speed |
| Late 1990s   | Switches take over                      | One port per PC; hubs and bridges disappear       |
| Today        | Switches everywhere                     | Standalone bridge boxes are rare                  |

### Summary

|                | Bridge                                | Switch                                  |
|----------------|---------------------------------------|-----------------------------------------|
| Function       | L2 forwarding by MAC                  | Same                                    |
| Ports          | Few (2–4)                             | Many (8–48+)                            |
| Typical use    | Joining segments into one LAN         | Connecting hosts directly to form a LAN |
| Implementation | Historically software (slower)        | Hardware ASICs (wire speed)             |
| Era            | Older term                            | Modern term                             |

The bridge as a hardware box is obsolete. **Bridging as a function is
everywhere**: in every switch, in software bridges (Linux, Docker, VMs), in
wireless bridges, and in the IEEE 802.1D/802.1Q standards.

> **Bridging** = forwarding frames between network segments based on MAC
> addresses, so the connected segments act as one LAN (one broadcast domain),
> while each segment stays its own collision domain.

---

## 6. Connecting Multiple Switches

```
        PC1  PC2                                  PC5  PC6
          \  /                                      \  /
        switch B ─────────── switch A ─────────── switch C
                  (uplink)              (uplink)
```

**All three switches are bridging.** None of them is "the bridge".

- Switch B bridges between its PC ports and its uplink to A.
- Switch A bridges between its port to B and its port to C.
- Switch C bridges between its PC ports and its uplink to A.

Switch A is not special in function, only in position. It is usually called a
**core**, **distribution** or **aggregation** switch.

### PC1 Sending to PC5

1. **Switch B:** its MAC table says PC5 is reached via the uplink, so it
   forwards the frame to A.
2. **Switch A:** its MAC table says PC5 is on the port toward C, so it forwards
   the frame to C.
3. **Switch C:** its MAC table says PC5 is on port X, so it delivers the frame.

Each switch only knows which of **its own** ports leads to a MAC. For example,
A lists PC1 and PC2 on its "port to B".

### The Result: One LAN

All PCs share one broadcast domain and one IP subnet. No router is needed
between them.

### What Would Change Things

- **To split it into separate LANs:** replace A with a router, or use VLANs.
- **Adding a link B ─── C creates a loop.** Broadcasts would circulate forever
  (a broadcast storm). Switches run **STP (Spanning Tree Protocol)** to detect
  loops and block a redundant link.

---

## 7. Uplinks and Downlinks

An **uplink** is a connection from a device toward the upper, more central part
of the network (core, router, Internet). A **downlink** (or access port) leads
toward end devices.

```
                 switch A          ← upper level (core)
                /        \
         uplink            uplink
              /            \
        switch B          switch C  ← lower level (access)
         /   \             /   \
       PC1   PC2         PC5   PC6  ← end devices
```

The same cable is an uplink from B's view and a downlink from A's view.

### Position, Not Direction

Links are usually full-duplex, and data flows both ways on both kinds of link.
**"Uplink" describes where the link leads in the hierarchy, not which way the
data flows.** It is like calling a road the one "toward downtown": cars still
drive both ways on it.

```
        Internet
           │
        Router            ← top
           │
       Core switch
        /      \
  Access sw   Access sw
    /  \        /  \
  PCs  PCs    PCs  PCs    ← bottom (edge)
```

### Why the Label Is Useful

- **Capacity planning:** traffic from many lower ports concentrates onto one
  uplink. Twenty-four PCs at 1 Gbps can saturate a 1 Gbps uplink, so uplinks
  are often faster (10/25/100 Gbps) or aggregated.
- **Configuration:** uplinks are often trunk ports carrying multiple VLANs, use
  link aggregation, or point toward the STP root.
- **Troubleshooting:** "Switch B lost its uplink" means B's PCs can still talk to
  each other but cannot reach anything else.

### "Uplink Port" on Hardware

Switches often have ports labeled *uplink*. They are usually faster (for
example SFP+ 10 Gbps on a 1 Gbps switch) and placed separately. Functionally
they are still normal switch ports.

On old hubs, the uplink port had internally crossed wires so two hubs could be
joined with a straight cable. Modern ports detect this automatically
(Auto-MDIX), so this meaning is mostly historical.

### Two Meanings of "Uplink"

| Context                    | "Uplink" means                          | Example                                  |
|----------------------------|-----------------------------------------|------------------------------------------|
| LAN topology (switches)    | Link toward the core/top                | "Port 48 is the uplink to the core switch" |
| ISP / mobile / satellite   | Traffic from user to network (upload)   | "100 Mbps downlink, 20 Mbps uplink"      |

The direction meaning is used where bandwidth is asymmetric, as in ADSL or
cellular.

---

## 8. ARP: Address Resolution Protocol

### The Problem

A device on a LAN has two addresses:

- **IP address** (Layer 3), e.g. `192.168.1.20`. It is logical, assigned by
  configuration or DHCP.
- **MAC address** (Layer 2), e.g. `AA:BB:CC:11:22:33`. It is burned into the NIC.

Applications use IP addresses, but switches only understand MAC addresses, and
every Ethernet frame needs a destination MAC. **ARP finds the MAC address that
belongs to a known IP address.**

### How It Works

```
PC1: 192.168.1.10 / MAC 11:11:11:11:11:11
PC2: 192.168.1.20 / MAC 22:22:22:22:22:22
PC3: 192.168.1.30 / MAC 33:33:33:33:33:33
```

1. **ARP Request (broadcast):** PC1 sends to `FF:FF:FF:FF:FF:FF`:
   *"Who has 192.168.1.20? Tell 192.168.1.10 (MAC 11:11:11:11:11:11)."*
   The switch floods it to every port in the broadcast domain.
2. **Others check:** PC3 sees it is not its IP and ignores the request. PC2
   recognizes its own IP.
3. **ARP Reply (unicast):** PC2 replies directly to PC1:
   *"192.168.1.20 is at 22:22:22:22:22:22."*
4. **Caching:** PC1 stores the mapping in its **ARP cache** for a few minutes.
   PC2 usually caches PC1's mapping from the request too.

View the cache:

- Windows / macOS: `arp -a`
- Linux: `ip neigh`

### ARP Works Only Inside the Local Network

ARP requests are broadcasts, and broadcasts stop at routers. Before sending, a
host compares the destination with its own subnet using the subnet mask:

- **Same subnet:** ARP for the destination's MAC directly.
- **Different subnet:** ARP for the **default gateway's** MAC and send the frame
  to the router.

This is why every host needs a default gateway setting.

### Security Note

ARP has no authentication. An attacker can send fake replies ("192.168.1.1 is at
*my* MAC"). This is **ARP spoofing**, a man-in-the-middle technique. Managed
switches counter it with features such as Dynamic ARP Inspection.

### Summary

|              |                                            |
|--------------|--------------------------------------------|
| Purpose      | Find the MAC address for a known IP address |
| Scope        | One broadcast domain (LAN/subnet) only     |
| Request      | Broadcast: "Who has IP X?"                 |
| Reply        | Unicast: "IP X is at MAC Y"                |
| Optimization | ARP cache                                  |

---

## 9. VLAN: Virtual LAN

### The Problem

Switches do not split broadcast domains, so a growing switched network becomes
one huge broadcast domain:

- **Broadcast traffic** grows with network size and reaches every device.
- **No isolation:** guests, staff, servers and cameras can all reach each other
  directly.
- **Broadcast storms** spread everywhere.

Splitting with routers alone would require separate switches per group. It also
fails when one group (e.g. Sales) sits on several floors.

### The Solution

A **VLAN** divides one physical switch, or a group of switches, into several
**logical** switches. Each VLAN is:

- its own broadcast domain,
- usually its own IP subnet,
- isolated from other VLANs at Layer 2.

```
           ONE PHYSICAL SWITCH
┌───────────────────────────────────────────┐
│  VLAN 10 (Sales)     VLAN 20 (Engineering) │
│  [1] [2] [3]          [4] [5] [6]          │
└───────────────────────────────────────────┘
    │   │   │            │   │   │
   PC1 PC2 PC3          PC4 PC5 PC6
   192.168.10.x         192.168.20.x
```

An ARP broadcast from PC1 reaches only PC2 and PC3. PC1 cannot reach PC4
directly, even though both are on the same physical box.

### Access Ports and Trunk Ports

- **Access port:** belongs to one VLAN and connects an end device. The device
  sends normal frames and is unaware of VLANs.
- **Trunk port:** carries many VLANs over one link, between switches or between
  a switch and a router. Trunks are typically the uplinks.

### 802.1Q Tagging

On a trunk, the switch inserts a 4-byte **VLAN tag** into each frame so the
receiving switch knows which VLAN it belongs to:

```
Normal frame:  [Dest MAC][Src MAC][Type][Data][FCS]
Tagged frame:  [Dest MAC][Src MAC][802.1Q tag: VLAN 10][Type][Data][FCS]
```

```
PC1 ──access(VLAN10)── Switch A ══trunk══ Switch B ──access(VLAN10)── PC7
                         adds tag         removes tag
                         "VLAN 10"
```

1. PC1 sends a normal frame.
2. Switch A sees it arrived on a VLAN 10 access port and adds the tag before
   sending it out the trunk.
3. Switch B reads the tag, forwards the frame only to VLAN 10 ports and removes
   the tag.
4. PC7 receives a normal frame.

VLANs can therefore stretch across many switches over trunks.

### Communication Between VLANs

Different VLANs are different broadcast domains and subnets, so traffic between
them requires **routing**:

1. **Router-on-a-stick:** one router connected to the switch with a trunk. It
   has one subinterface per VLAN, each acting as that VLAN's default gateway.
2. **Layer 3 switch:** a switch with built-in routing. This is common in
   enterprises.

This is a benefit: the routing point is where **firewall rules** can be applied,
for example "Guests may reach the Internet but not the servers."

### Summary

|               |                                                         |
|---------------|---------------------------------------------------------|
| Purpose       | Split one physical network into several logical LANs    |
| Effect        | Each VLAN = its own broadcast domain + subnet           |
| Access port   | One VLAN, for end devices, untagged                     |
| Trunk port    | Many VLANs, between switches/routers, tagged (802.1Q)   |
| Between VLANs | Requires routing (router or Layer 3 switch)             |

---

## 10. A Packet's Journey: From Your PC to a Website

### Setup

```
[Your PC] ── [Switch] ── [Home Router] ── ISP ── Internet routers ── [Web Server]
192.168.1.10          192.168.1.1 (LAN)                              93.184.216.34
MAC: AA:AA..          MAC: RR:RR.. (LAN side)                        (example.com)
                      203.0.113.5 (public WAN IP)
```

The PC already has (usually from DHCP):

- IP `192.168.1.10`, mask `255.255.255.0`
- Default gateway `192.168.1.1`
- A DNS server, e.g. `8.8.8.8`

The user types `example.com` into the browser.

### Step 1: DNS, from Name to IP Address

The PC asks the DNS server for the IP address of `example.com`. This query is
itself a packet making the journey below in miniature. Answer:
`93.184.216.34`.

### Step 2: Local or Remote?

- My network: `192.168.1.0/24`
- Destination: `93.184.216.34`, which is **not** in my network.

The packet must go through the **default gateway**.

### Step 3: ARP for the Gateway

If the router's MAC is not cached, the PC broadcasts *"Who has 192.168.1.1?"*
and the router replies with `RR:RR:RR:RR:RR:RR`. The PC never ARPs for the
remote server, which is outside its broadcast domain.

### Step 4: Build the Frame

```
┌──────────────── Ethernet frame ─────────────────────┐
│ Dst MAC: RR:RR (router)   Src MAC: AA:AA (PC)       │
│ ┌────────────── IP packet ───────────────────────┐  │
│ │ Src IP: 192.168.1.10   Dst IP: 93.184.216.34   │  │
│ │ ┌──────────── TCP segment ───────────────────┐ │  │
│ │ │ Src port: 51000   Dst port: 443 (HTTPS)    │ │  │
│ │ │ [ data: encrypted HTTP request ]           │ │  │
│ │ └────────────────────────────────────────────┘ │  │
│ └────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────┘
```

- **MAC addresses** identify the **next hop** (the router).
- **IP addresses** identify the **final destination** (the web server).

### Step 5: The Switch Forwards It

The switch reads only the destination MAC, looks it up in its MAC table and
sends the frame out the router's port. It never looks at the IP address.

### Step 6: The Router Does Its Job

1. **Removes the Ethernet frame.** Its job is done.
2. **Reads the destination IP** and consults the routing table: send it out the
   WAN port toward the ISP.
3. **NAT:** private addresses cannot be used on the Internet, so the router
   rewrites the source address and records the mapping:
   `192.168.1.10:51000` → `203.0.113.5:62000`.
4. **Decrements TTL**, which prevents packets from looping forever.
5. **Builds a new Layer 2 frame** for the next link, possibly on a different
   medium (fiber, DSL, cable).

### Step 7: Across the Internet, Hop by Hop

Typically 10–20 routers repeat the same cycle:

> Remove the frame → read the destination IP → check the routing table →
> build a new frame → send to the next router

| Field                  | Along the way                                       |
|------------------------|-----------------------------------------------------|
| Source/Dest **MAC**    | **Changes at every hop** (meaningful on one link only) |
| Source/Dest **IP**     | **Stays the same** end to end (except NAT at the edges) |

Trace the hops:

- Windows: `tracert example.com`
- Linux/macOS: `traceroute example.com`

### Step 8: Arrival at the Server

The last router sees that the destination is directly connected, ARPs for the
server's MAC and delivers the frame. The server unpacks each layer:

Ethernet ("my MAC") → IP ("my IP") → TCP port 443 ("hand it to the web server
software").

### Step 9: The Response Comes Back

The server replies from `93.184.216.34:443` to `203.0.113.5:62000`. The reply
travels back hop by hop. The home router looks up its NAT table
(`62000 → 192.168.1.10:51000`), rewrites the destination, frames it for the
PC's MAC, and the switch delivers it. The browser displays the page.

### Simplifications

Before the request itself, more exchanges take place, each making the same
journey:

- **TCP three-way handshake** (SYN → SYN-ACK → ACK) to set up the connection.
- **TLS handshake** to set up encryption for HTTPS.

### The Whole Picture

```
 Your PC          Switch              Router                Internet           Server
   │                │                   │                      │                 │
   │ DNS lookup ─────────────────────────────────────────────────► (IP found)    │
   │ "Remote? yes → use gateway"        │                      │                 │
   │ ARP: who is 192.168.1.1? ─►(flood)►│                      │                 │
   │◄──────────── ARP reply ────────────│                      │                 │
   │ frame to router MAC ─►(MAC lookup)►│                      │                 │
   │                │       NAT, routing, new frame ──────────►│ hop..hop..hop ─►│
   │                │                   │                      │                 │
   │◄──────────────────────────────── response (reverse NAT) ◄───────────────────│
```

| Concept          | Role in the journey                                          |
|------------------|--------------------------------------------------------------|
| Switch           | Moves frames inside the LAN using MAC addresses              |
| Broadcast domain | Defines how far the ARP request reaches                      |
| ARP              | Finds the gateway's MAC address                              |
| Default gateway  | The exit from the local network                              |
| Router           | Moves packets between networks using IP; performs NAT        |
| MAC vs. IP       | MAC = next hop (changes); IP = final destination (stays)     |
| VLAN             | In larger networks, determines the broadcast domain and gateway |
| TCP/UDP ports    | Deliver data to the right application (443 = HTTPS)          |

> **Key takeaway:** IP addresses get the packet to its destination across many
> networks; MAC addresses carry it one link at a time. Switches handle the link;
> routers handle the path between networks.

---

## 11. Why These Terms Often Seem Confusing

- **Terms come from different eras.** Bridges, hubs and collision domains come
  from 1980s–90s shared-cable networks. They are often presented alongside
  modern switches without explaining that one replaced the other.
- **Words are reused.** "Port" (physical vs. TCP/UDP), "uplink" (position vs.
  direction) and "gateway" (general concept vs. default gateway setting) each
  have several meanings.
- **Definitions without the problem.** "A switch splits collision domains" only
  makes sense once the problem it solves (shared wire, collisions) is clear.
- **Written for experts.** Vendor documentation often assumes the basics are
  already known.

Reading tips:

- For each new term, ask **which layer** it works at and **what problem** it solves.
- If a word seems to contradict itself, check whether it has **two meanings**.
- Experiment hands-on: **Packet Tracer** or **GNS3** for simulation, and
  **Wireshark** to watch real ARP broadcasts and switch behavior.

---

