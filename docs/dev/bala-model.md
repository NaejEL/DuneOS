# Balancing robot plant model

The balancing app's gains are solved from a model of the robot: a body on a wheel axle, two geared DC
motors, one command shared by both wheels. This page derives the equations, with the inertia of the
wheels and the inertia of the motors' rotors kept apart, and says where each term appears in
`apps/user/bala/bala_model.c` and in the simulator (`tests/host/test_bala_sim.c`).

## Coordinates and parameters

| symbol | meaning | field of `bala_model_t` |
| --- | --- | --- |
| x, v | position and speed of the axle over the ground | state |
| theta, omega | lean from the vertical (positive forward) and its rate | state |
| m | mass of the body (without the wheels) | `m_body` |
| l | height of the body's centre of mass above the axle | `l_com` |
| I_b | inertia of the body about its centre of mass | `i_body` |
| m_w | mass of the wheels | `m_wheels` |
| I_w | inertia of the wheels about their axis, both together | `i_wheels` |
| I_r | the gearbox's rotor inertia reflected to the wheel, both motors | `i_rotor` |
| r | wheel radius | `r_wheel` |
| tau | torque the motors exert between the body and the wheels | |

`I_w` is turned by the wheel's rotation over the ground, phi = x / r. `I_r` is turned by the rotation of
the wheel **relative to the body**, phi - theta: a rotor sits in the body and spins at the gearbox ratio
times that relative speed, so its kinetic energy is (1/2) I_r (x'/r - theta')^2. Putting it with the
wheel's own inertia, as a single lumped term on x'/r, treats the rotor as if it turned with the wheel
over the ground; it does not, and the body equation and the coupling between the two equations lose a term.
`i_rotor` is 0 by default, which gives back the lumped model exactly (the whole of the old `i_wheels`
stays on the wheel's rotation).

## Equations

Kinetic energy and potential energy:

    T = (1/2) a x'^2 + b cos(theta) x' theta' + (1/2) c theta'^2 + (1/2) I_r (x'/r - theta')^2
    V = b g cos(theta)

    a = m_w + I_w / r^2 + m,   b = m l,   c = m l^2 + I_b

The motors act between the body and the wheel, so the work of a torque tau over a displacement
is tau (delta phi - delta theta): the force on x is tau / r and the force on theta is -tau. Lagrange's
equations give, with M(theta) the mass matrix:

    M(theta) [x'', theta'']^T = [ tau / r + b sin(theta) theta'^2 ,  -tau + b g sin(theta) ]^T

    M = [ a + I_r / r^2          b cos(theta) - I_r / r ]
        [ b cos(theta) - I_r / r      c + I_r           ]

The rotor adds I_r/r^2 to the wheel term, I_r to the body term and subtracts I_r/r from the coupling.
The motor torque is tau = t_stall (u - (x'/r - theta') / w_noload): the back-EMF opposes the same
relative speed. With I_r = 0 these are the equations the model always had.

## The linearisation

About upright (cos = 1, sin = theta, products of small quantities dropped), with a' = a + I_r/r^2,
b' = b - I_r/r, c' = c + I_r and d = a' c' - b'^2:

    x''     = (c' F_x - b' F_theta) / d  - b' b g theta / d
    theta'' = (a' F_theta - b' F_x) / d  + a' b g theta / d      (F_x = tau / r, F_theta = -tau)

The gravity term keeps b = m l (it comes from the potential), the mass matrix takes b'. `bala_model_linear`
builds these with `ku = c'/r + b'` and `kw = a' + b'/r`. When `i_rotor` is 0, a' = a, b' = b, c' = c, the
float expressions are the same ones evaluated before and the gains are identical.

## Energy

With no motor torque (`t_stall` 0) and no friction, T + V is constant. The simulator's tests integrate a
swinging, rolling body for 1.5 s and check that the total energy stays within a few microjoules of its
start, and that leaving out the rotor term makes it drift by 0.29 J: the rotor term is what keeps the
energy balanced.

## The body equation with the motors off

Let v = x' - r theta' be the wheel's speed against the chassis (what the encoders measure). Substituting
x'' = v' + r theta'' in the second row, the rotor inertia cancels from the coefficient of theta'':

    (L + r cos(theta)) theta'' + (cos(theta) + kappa) v' = g sin(theta - theta0)

    L = (m l^2 + I_b) / (m l)           the inertia about the axle over the static moment, a length
    kappa = - I_r / (r m l)             the rotor's share of the coupling
    theta0                              the sensor's offset from the true vertical

This holds whenever nothing but gravity and the gearbox acts on the body, which is the case in a fall with
the motors off and before the body meets the floor. It does not involve the wheels' inertia or the motors'
strength. A recording of such falls fixes L, hence the inertia about the axle `m l L`, once `m l` is known
and `kappa` is known or small; the wheel's acceleration follows the body's in a fall, so L and kappa cannot
be told apart from the fall alone. See [the recordings page](bala-recordings.md) for the `falls` mode.
