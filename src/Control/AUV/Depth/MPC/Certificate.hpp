//***************************************************************************
// Copyright 2007-2026 Universidade do Porto - Faculdade de Engenharia      *
// Laboratório de Sistemas e Tecnologia Subaquática (LSTS)                  *
//***************************************************************************
// This file is part of DUNE: Unified Navigation Environment.               *
//                                                                          *
// Commercial Licence Usage                                                 *
// Licencees holding valid commercial DUNE licences may use this file in    *
// accordance with the commercial licence agreement provided with the       *
// Software or, alternatively, in accordance with the terms contained in a  *
// written agreement between you and Faculdade de Engenharia da             *
// Universidade do Porto. For licensing terms, conditions, and further      *
// information contact lsts@fe.up.pt.                                       *
//                                                                          *
// Modified European Union Public Licence - EUPL v.1.1 Usage                *
// Alternatively, this file may be used under the terms of the Modified     *
// EUPL, Version 1.1 only (the "Licence"), appearing in the file LICENCE.md *
// included in the packaging of this file. You may not use this work        *
// except in compliance with the Licence. Unless required by applicable     *
// law or agreed to in writing, software distributed under the Licence is   *
// distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF     *
// ANY KIND, either express or implied. See the Licence for the specific    *
// language governing permissions and limitations at                        *
// https://github.com/LSTS/dune/blob/master/LICENCE.md and                  *
// http://ec.europa.eu/idabc/eupl.html.                                     *
//***************************************************************************
// Author: João Bogas                                                       *
//***************************************************************************

#ifndef CONTROL_AUV_DEPTH_MPC_CERTIFICATE_HPP_INCLUDED_
#define CONTROL_AUV_DEPTH_MPC_CERTIFICATE_HPP_INCLUDED_

// ISO C++ 98 headers.
#include <cmath>
#include <limits>
#include <vector>
#include <algorithm>

// Local headers.
#include "MPC.hpp"
#include "Identification.hpp"

namespace Control
{
  namespace AUV
  {
    namespace Depth
    {
      namespace MPC
      {
        //! Vehicle seen by the certificate: pitch model, heave model and
        //! trim.
        struct PlantModel
        {
          //! Pitch model.
          PitchModel pitch;
          //! Heave gain g and lag Tz (s).
          double heave_gain, heave_lag;
          //! Trim H (m^2/s^2) and pitch moment bias dm (rad/s^2).
          double trim, moment;
        };

        //! Linear stability of the depth controller in closed loop with a
        //! plant model, the pitch controller of the autopilot and the fin
        //! delay (no limits active).
        //!
        //! The loop is simulated over one solve period from the hold
        //! equilibrium of the plant at 5 m; the period map is linearised
        //! by forward differences (exact for the affine loop up to the sine
        //! of the pitch) and the loop is stable when its spectral radius
        //! rho is below one.
        //!
        //! The certificate of a controller built from a fitted model asks
        //! for rho < 1 and a gain margin at the pitch reference (both
        //! directions) of at least min_margin on a set of plants: the fitted
        //! model with its fin effectiveness b scaled so that the response
        //! time of its pitch loop takes points values, geometrically
        //! spaced over [min(t_fit, t_check) / widen, max(t_fit, t_check) x
        //! widen] (t_fit the response time of the fitted model, t_check an
        //! independent estimate); and rho < 1 with extra_delay seconds of
        //! extra fin delay on the fitted model.
        class Certificate
        {
        public:
          //! Stability margins.
          struct Margins
          {
            //! Spectral radius of the period map.
            double rho;
            //! Gain margins at the pitch reference, up and down, and the
            //! smaller of the two (dB, NaN when rho >= 1).
            double up, down, gain;
          };

          //! One plant of the certificate.
          struct Point
          {
            //! Response time relative to the fitted model.
            double ratio;
            //! Scale of the fin effectiveness.
            double fin_scale;
            //! Margins.
            Margins margins;
          };

          //! Certificate.
          struct Result
          {
            //! Range of the response time, relative to the fitted model.
            double low, high;
            //! Plants checked, up to the first one that fails.
            std::vector<Point> points;
            //! Spectral radius with the extra fin delay.
            double rho_delay;
            //! True if every check passed.
            bool passed;
          };

          //! Certificate of a controller.
          //! @param[in] ctl controller (models built; its state is overwritten).
          //! @param[in] pm fitted plant.
          //! @param[in] pl pitch controller of the autopilot.
          //! @param[in] speed forward speed (m/s).
          //! @param[in] t_fit response time of the fitted model (s).
          //! @param[in] t_check independent estimate of the response time
          //! (s, not finite when there is none).
          //! @param[in] widen widening of the range of the response time.
          //! @param[in] points number of plants of the range.
          //! @param[in] min_margin smallest gain margin (dB).
          //! @param[in] extra_delay extra fin delay (s).
          //! @return certificate.
          static Result
          certify(MPC& ctl, const PlantModel& pm, const PitchLoop& pl, double speed, double t_fit, double t_check,
                  double widen, unsigned points, double min_margin, double extra_delay)
          {
            Result res;
            const double q = (std::isfinite(t_check) && t_check > 0.0) ? t_check / t_fit : 1.0;
            res.low = std::min(1.0, q) / widen;
            res.high = std::max(1.0, q) * widen;
            res.rho_delay = std::numeric_limits<double>::quiet_NaN();
            res.passed = false;

            bool ok = true;
            for (unsigned i = 0; i < points && ok; ++i)
            {
              double ratio = res.low;
              if (i + 1 == points)
                ratio = res.high;
              else if (i > 0)
                ratio = std::exp(std::log(res.low) + (static_cast<double>(i) / (points - 1))
                                 * (std::log(res.high) - std::log(res.low)));

              Point p;
              p.ratio = ratio;
              p.fin_scale = (std::fabs(ratio - 1.0) > 1e-3) ? finScale(pm.pitch, pl, speed, ratio) : 1.0;
              PlantModel pp = pm;
              pp.pitch.b *= p.fin_scale;
              p.margins = margins(ctl, pp, pl, speed);
              res.points.push_back(p);
              ok = p.margins.rho < 1.0 && p.margins.gain >= min_margin;
            }

            PlantModel pd = pm;
            pd.pitch.tau += extra_delay;
            res.rho_delay = radius(ctl, pd, pl, speed, 1.0);
            res.passed = ok && res.points.size() == points && res.rho_delay < 1.0;
            return res;
          }

          //! Spectral radius and gain margins at the pitch reference.
          static Margins
          margins(MPC& ctl, const PlantModel& pm, const PitchLoop& pl, double speed)
          {
            Margins m;
            m.rho = radius(ctl, pm, pl, speed, 1.0);
            m.up = m.down = m.gain = std::numeric_limits<double>::quiet_NaN();
            if (!(m.rho < 1.0))
              return m;

            m.up = 20.0 * std::log10(edge(ctl, pm, pl, speed, false));
            m.down = 20.0 * std::log10(edge(ctl, pm, pl, speed, true));
            m.gain = std::min(m.up, m.down);
            return m;
          }

          //! Spectral radius of the period map of the loop.
          //! @param[in] ctl controller.
          //! @param[in] pm plant.
          //! @param[in] pl pitch controller of the autopilot.
          //! @param[in] speed forward speed (m/s).
          //! @param[in] gain gain between the pitch reference and the
          //! pitch controller.
          //! @return spectral radius (9 when it cannot be computed).
          static double
          radius(MPC& ctl, const PlantModel& pm, const PitchLoop& pl, double speed, double gain)
          {
            ctl.setLinear(true);
            Loop loop(ctl, pm, pl, speed, gain);
            const unsigned n = loop.size();
            std::vector<double> x0(n), f0(n), x(n), fx(n);
            loop.initial(x0);
            loop.period(x0, f0);

            Matrix jac(n, n);
            for (unsigned i = 0; i < n; ++i)
            {
              x = x0;
              x[i] += c_eps;
              loop.period(x, fx);
              for (unsigned j = 0; j < n; ++j)
                jac(j, i) = (fx[j] - f0[j]) / c_eps;
            }

            ctl.setLinear(false);
            const double r = spectralRadius(jac);
            return std::isfinite(r) ? r : 9.0;
          }

          //! Scale of the fin effectiveness b that gives the pitch loop of
          //! a model ratio times its response time (bisection).
          static double
          finScale(const PitchModel& md, const PitchLoop& pl, double speed, double ratio)
          {
            const double goal = ratio * Identification::loopT63(md, pl, speed);
            double lo = (ratio < 1.0) ? 1.0 : 1.0 / 32.0;
            double hi = (ratio < 1.0) ? 32.0 : 1.0;
            PitchModel m = md;
            for (unsigned i = 0; i < 30; ++i)
            {
              const double mid = std::sqrt(lo * hi);
              m.b = md.b * mid;
              if (Identification::loopT63(m, pl, speed) > goal)
                lo = mid;
              else
                hi = mid;
            }
            return std::sqrt(lo * hi);
          }

          //! Spectral radius of a square matrix (balancing, Hessenberg
          //! reduction and shifted QR). Not finite when the QR iteration
          //! does not converge.
          static double
          spectralRadius(Matrix a)
          {
            const unsigned n = a.rows;
            if (n == 0)
              return 0.0;

            balance(a);
            hessenberg(a);

            std::vector<double> wr(n + 1, 0.0), wi(n + 1, 0.0);
            if (!eigenvalues(a, wr, wi))
              return std::numeric_limits<double>::quiet_NaN();

            double r = 0.0;
            for (unsigned i = 1; i <= n; ++i)
              r = std::max(r, std::sqrt(wr[i] * wr[i] + wi[i] * wi[i]));
            return r;
          }

        private:
          //! Step of the difference Jacobian.
          static constexpr double c_eps = 1e-6;
          //! Depth of the equilibrium (m).
          static constexpr double c_depth = 5.0;
          //! Integration substeps of the plant per control period.
          static const unsigned c_substeps = 5;

          //! Largest gain at the pitch reference that keeps the loop
          //! stable, between 1 and 16 (or its inverse for a smaller gain;
          //! geometric bisection).
          static double
          edge(MPC& ctl, const PlantModel& pm, const PitchLoop& pl, double speed, bool down)
          {
            double lo = 1.0;
            double hi = 16.0;
            if (radius(ctl, pm, pl, speed, down ? 1.0 / hi : hi) < 1.0)
              return hi;
            for (unsigned i = 0; i < 8; ++i)
            {
              const double mid = std::sqrt(lo * hi);
              if (radius(ctl, pm, pl, speed, down ? 1.0 / mid : mid) < 1.0)
                lo = mid;
              else
                hi = mid;
            }
            return lo;
          }

          //! Plant, pitch controller of the autopilot and depth controller
          //! over one solve period. State: plant [z, zd, theta, q, fin
          //! delay register (oldest first), pitch integral, last pitch
          //! reference], then the controller state.
          class Loop
          {
          public:
            Loop(MPC& ctl, const PlantModel& pm, const PitchLoop& pl, double speed, double gain):
              m_ctl(ctl),
              m_pm(pm),
              m_pl(pl),
              m_speed(speed),
              m_gain(gain),
              m_dt(ctl.getTimestep()),
              m_nd(static_cast<unsigned>(Solver::roundEven(pm.pitch.tau / ctl.getTimestep()))),
              m_np(4 + m_nd + 1 + 2),
              m_nc(ctl.getStateSize())
            { }

            unsigned
            size(void) const
            {
              return m_np + m_nc;
            }

            //! Hold equilibrium of the plant (pitch integral at zero) and
            //! the controller restarted there.
            void
            initial(std::vector<double>& x) const
            {
              const double u = m_speed;
              const double th0 = std::asin(Solver::trim(m_pm.trim / (m_pm.heave_gain * u * u), -0.9, 0.9));
              const double m0 = (m_pm.pitch.c * std::sin(th0) - m_pm.moment) / (m_pm.pitch.b * u * u);

              x.assign(size(), 0.0);
              x[0] = c_depth;
              x[1] = 0.0;
              x[2] = th0;
              x[3] = 0.0;
              for (unsigned i = 0; i <= m_nd; ++i)
                x[4 + i] = m0;
              x[4 + m_nd + 1] = 0.0;
              x[4 + m_nd + 2] = 0.0;

              m_ctl.restartAt(c_depth, 0.0, th0, m_pm.trim, 0.0);
              m_ctl.getState(&x[m_np]);
            }

            //! One solve period from state x.
            void
            period(const std::vector<double>& x, std::vector<double>& out)
            {
              double z = x[0];
              double zd = x[1];
              double th = x[2];
              double q = x[3];
              m_buf.assign(x.begin() + 4, x.begin() + 4 + m_nd + 1);
              double ip = x[4 + m_nd + 1];
              double pref_prev = x[4 + m_nd + 2];
              m_ctl.setState(&x[m_np]);

              const PitchModel& md = m_pm.pitch;
              const double ue = std::max(m_speed, 0.2);
              const double h = m_dt / static_cast<double>(c_substeps);
              const unsigned ns = m_ctl.getStepsPerSolve();

              for (unsigned k = 0; k < ns; ++k)
              {
                const double y = m_ctl.step(c_depth, z, th, m_speed);
                const double pref = m_gain * y;

                const double ref_rate = (pref - pref_prev) / m_dt;
                pref_prev = pref;
                const double perr = pref - th;
                const double dterm = m_pl.ref_rate ? (ref_rate - q) : -q;
                const double m = m_pl.kp * perr + m_pl.kd * dterm + ip;
                ip += m_pl.ki * perr * m_dt;

                for (unsigned i = 0; i < m_nd; ++i)
                  m_buf[i] = m_buf[i + 1];
                m_buf[m_nd] = m;
                const double mact = m_buf[0];

                for (unsigned j = 0; j < c_substeps; ++j)
                {
                  const double qd = -md.a * ue * q - md.c * std::sin(th) + md.b * ue * ue * mact + m_pm.moment;
                  const double zdd = (-m_pm.heave_gain * ue * std::sin(th) + m_pm.trim / ue - zd) / m_pm.heave_lag;
                  th += h * q;
                  q += h * qd;
                  z += h * zd;
                  zd += h * zdd;
                }
              }

              out.resize(size());
              out[0] = z;
              out[1] = zd;
              out[2] = th;
              out[3] = q;
              for (unsigned i = 0; i <= m_nd; ++i)
                out[4 + i] = m_buf[i];
              out[4 + m_nd + 1] = ip;
              out[4 + m_nd + 2] = pref_prev;
              m_ctl.getState(&out[m_np]);
            }

          private:
            MPC& m_ctl;
            PlantModel m_pm;
            PitchLoop m_pl;
            double m_speed;
            double m_gain;
            double m_dt;
            unsigned m_nd;
            unsigned m_np;
            unsigned m_nc;
            std::vector<double> m_buf;
          };

          //! Balance a matrix (similarity by powers of two).
          static void
          balance(Matrix& a)
          {
            const unsigned n = a.rows;
            const double radix = 2.0;
            const double sqrdx = radix * radix;
            bool done = false;

            while (!done)
            {
              done = true;
              for (unsigned i = 0; i < n; ++i)
              {
                double r = 0.0;
                double c = 0.0;
                for (unsigned j = 0; j < n; ++j)
                {
                  if (j != i)
                  {
                    c += std::fabs(a(j, i));
                    r += std::fabs(a(i, j));
                  }
                }

                if (c != 0.0 && r != 0.0)
                {
                  double g = r / radix;
                  double f = 1.0;
                  const double s = c + r;
                  while (c < g)
                  {
                    f *= radix;
                    c *= sqrdx;
                  }
                  g = r * radix;
                  while (c > g)
                  {
                    f /= radix;
                    c /= sqrdx;
                  }

                  if ((c + r) / f < 0.95 * s)
                  {
                    done = false;
                    g = 1.0 / f;
                    for (unsigned j = 0; j < n; ++j)
                      a(i, j) *= g;
                    for (unsigned j = 0; j < n; ++j)
                      a(j, i) *= f;
                  }
                }
              }
            }
          }

          //! Reduce to upper Hessenberg form by elimination with pivoting.
          static void
          hessenberg(Matrix& a)
          {
            const unsigned n = a.rows;
            for (unsigned m = 1; m + 1 < n; ++m)
            {
              double x = 0.0;
              unsigned i = m;
              for (unsigned j = m; j < n; ++j)
              {
                if (std::fabs(a(j, m - 1)) > std::fabs(x))
                {
                  x = a(j, m - 1);
                  i = j;
                }
              }

              if (i != m)
              {
                for (unsigned j = m - 1; j < n; ++j)
                  std::swap(a(i, j), a(m, j));
                for (unsigned j = 0; j < n; ++j)
                  std::swap(a(j, i), a(j, m));
              }

              if (x != 0.0)
              {
                for (i = m + 1; i < n; ++i)
                {
                  double y = a(i, m - 1);
                  if (y != 0.0)
                  {
                    y /= x;
                    a(i, m - 1) = y;
                    for (unsigned j = m; j < n; ++j)
                      a(i, j) -= y * a(m, j);
                    for (unsigned j = 0; j < n; ++j)
                      a(j, m) += y * a(j, i);
                  }
                }
              }
            }

            for (unsigned i = 2; i < n; ++i)
            {
              for (unsigned j = 0; j + 1 < i; ++j)
                a(i, j) = 0.0;
            }
          }

          //! Eigenvalues of an upper Hessenberg matrix (shifted QR, the
          //! matrix is destroyed). Indices of wr and wi start at 1.
          //! @return false if the iteration does not converge.
          static bool
          eigenvalues(Matrix& mat, std::vector<double>& wr, std::vector<double>& wi)
          {
            const int n = static_cast<int>(mat.rows);
            // One-based access.
            struct A
            {
              Matrix& m;
              double&
              operator()(int i, int j)
              {
                return m(static_cast<unsigned>(i - 1), static_cast<unsigned>(j - 1));
              }
            } a = {mat};

            double anorm = 0.0;
            for (int i = 1; i <= n; ++i)
            {
              for (int j = std::max(i - 1, 1); j <= n; ++j)
                anorm += std::fabs(a(i, j));
            }

            int nn = n;
            double t = 0.0;
            double p = 0.0, q = 0.0, r = 0.0, s = 0.0, w = 0.0, x = 0.0, y = 0.0, z = 0.0;

            while (nn >= 1)
            {
              int its = 0;
              int l = 0;
              do
              {
                for (l = nn; l >= 2; --l)
                {
                  s = std::fabs(a(l - 1, l - 1)) + std::fabs(a(l, l));
                  if (s == 0.0)
                    s = anorm;
                  if (std::fabs(a(l, l - 1)) + s == s)
                  {
                    a(l, l - 1) = 0.0;
                    break;
                  }
                }

                x = a(nn, nn);
                if (l == nn)
                {
                  wr[nn] = x + t;
                  wi[nn--] = 0.0;
                }
                else
                {
                  y = a(nn - 1, nn - 1);
                  w = a(nn, nn - 1) * a(nn - 1, nn);
                  if (l == nn - 1)
                  {
                    p = 0.5 * (y - x);
                    q = p * p + w;
                    z = std::sqrt(std::fabs(q));
                    x += t;
                    if (q >= 0.0)
                    {
                      z = p + (p >= 0.0 ? std::fabs(z) : -std::fabs(z));
                      wr[nn - 1] = wr[nn] = x + z;
                      if (z != 0.0)
                        wr[nn] = x - w / z;
                      wi[nn - 1] = wi[nn] = 0.0;
                    }
                    else
                    {
                      wr[nn - 1] = wr[nn] = x + p;
                      wi[nn - 1] = -(wi[nn] = z);
                    }
                    nn -= 2;
                  }
                  else
                  {
                    if (its == 60)
                      return false;
                    if (its == 10 || its == 20 || its == 40)
                    {
                      t += x;
                      for (int i = 1; i <= nn; ++i)
                        a(i, i) -= x;
                      s = std::fabs(a(nn, nn - 1)) + std::fabs(a(nn - 1, nn - 2));
                      y = x = 0.75 * s;
                      w = -0.4375 * s * s;
                    }
                    ++its;

                    int m = nn - 2;
                    for (; m >= l; --m)
                    {
                      z = a(m, m);
                      r = x - z;
                      s = y - z;
                      p = (r * s - w) / a(m + 1, m) + a(m, m + 1);
                      q = a(m + 1, m + 1) - z - r - s;
                      r = a(m + 2, m + 1);
                      s = std::fabs(p) + std::fabs(q) + std::fabs(r);
                      p /= s;
                      q /= s;
                      r /= s;
                      if (m == l)
                        break;
                      const double u = std::fabs(a(m, m - 1)) * (std::fabs(q) + std::fabs(r));
                      const double v = std::fabs(p) * (std::fabs(a(m - 1, m - 1)) + std::fabs(z) + std::fabs(a(m + 1, m + 1)));
                      if (u + v == v)
                        break;
                    }

                    for (int i = m + 2; i <= nn; ++i)
                    {
                      a(i, i - 2) = 0.0;
                      if (i != m + 2)
                        a(i, i - 3) = 0.0;
                    }

                    for (int k = m; k <= nn - 1; ++k)
                    {
                      if (k != m)
                      {
                        p = a(k, k - 1);
                        q = a(k + 1, k - 1);
                        r = 0.0;
                        if (k != nn - 1)
                          r = a(k + 2, k - 1);
                        if ((x = std::fabs(p) + std::fabs(q) + std::fabs(r)) != 0.0)
                        {
                          p /= x;
                          q /= x;
                          r /= x;
                        }
                      }

                      const double nrm = std::sqrt(p * p + q * q + r * r);
                      if ((s = (p >= 0.0 ? nrm : -nrm)) != 0.0)
                      {
                        if (k == m)
                        {
                          if (l != m)
                            a(k, k - 1) = -a(k, k - 1);
                        }
                        else
                        {
                          a(k, k - 1) = -s * x;
                        }
                        p += s;
                        x = p / s;
                        y = q / s;
                        z = r / s;
                        q /= p;
                        r /= p;
                        for (int j = k; j <= nn; ++j)
                        {
                          p = a(k, j) + q * a(k + 1, j);
                          if (k != nn - 1)
                          {
                            p += r * a(k + 2, j);
                            a(k + 2, j) -= p * z;
                          }
                          a(k + 1, j) -= p * y;
                          a(k, j) -= p * x;
                        }
                        const int mmin = (nn < k + 3) ? nn : k + 3;
                        for (int i = l; i <= mmin; ++i)
                        {
                          p = x * a(i, k) + y * a(i, k + 1);
                          if (k != nn - 1)
                          {
                            p += z * a(i, k + 2);
                            a(i, k + 2) -= p * r;
                          }
                          a(i, k + 1) -= p * q;
                          a(i, k) -= p;
                        }
                      }
                    }
                  }
                }
              }
              while (l < nn - 1);
            }

            return true;
          }
        };

        //! Weights of the depth controller from a pitch model: the tuning
        //! rule of the deployed controller applied to the model.
        //!
        //! With the closed pitch loop wn^2 = c + b u^2 Kp, 2 zeta wn = a u +
        //! b u^2 Kd, the pitch-error boost kap raises the stiffness to the
        //! damping 0.8 (kap within [0.5, 2]): wn_e^2 = c + b u^2 Kp (1 +
        //! kap). The lag from the pitch reference to the depth rate is
        //! T_eq = 2 zeta_e / wn_e + tau + Tz. Then:
        //!   depth rate weight  (rate_horizon T_eq)^2,
        //!   move weight        10 (g u T_eq)^2,
        //!   trim time constant T_eq / 0.525, pitch offset time constant
        //!   T_eq / 0.28.
        struct Tuning
        {
          //! Lag from the pitch reference to the depth rate (s).
          static double
          lag(const PitchModel& md, const PitchLoop& pl, double heave_lag, double speed)
          {
            const double bu = md.b * speed * speed;
            const double two_zw = md.a * speed + bu * pl.kd;
            const double wn_t = two_zw / (2.0 * 0.8);
            const double kap = Solver::trim((wn_t * wn_t - md.c) / (bu * pl.kp) - 1.0, 0.5, 2.0);
            const double wn_e = std::sqrt(md.c + bu * pl.kp * (1.0 + kap));
            const double zeta_e = two_zw / (2.0 * wn_e);
            return 2.0 * zeta_e / wn_e + md.tau + heave_lag;
          }

          //! Controller parameters for a model.
          //! @param[in] base current parameters (all but the model and the
          //! weights are kept).
          //! @param[in] md pitch model.
          //! @param[in] pl pitch controller of the autopilot.
          //! @param[in] speed forward speed (m/s).
          //! @param[in] rate_horizon depth rate weight, in lags T_eq.
          //! @return parameters.
          static MPC::Arguments
          retune(const MPC::Arguments& base, const PitchModel& md, const PitchLoop& pl, double speed, double rate_horizon)
          {
            const double t_eq = lag(md, pl, base.heave_lag, speed);
            const double kz = 0.35 / t_eq;
            const double gu = base.heave_gain * speed;

            MPC::Arguments args = base;
            args.pitch_damping = md.a;
            args.pitch_stiffness = md.c;
            args.pitch_fin_gain = md.b;
            args.pitch_delay = md.tau;
            args.rate_weight = (rate_horizon * t_eq) * (rate_horizon * t_eq);
            args.move_weight = 10.0 * (gu * t_eq) * (gu * t_eq);
            args.trim_time = 1.0 / (1.5 * kz);
            args.offset_time = 1.0 / (4.0 * 0.2 * kz);
            return args;
          }
        };
      }
    }
  }
}

#endif
