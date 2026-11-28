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

#ifndef CONTROL_AUV_DEPTH_MPC_IDENTIFICATION_HPP_INCLUDED_
#define CONTROL_AUV_DEPTH_MPC_IDENTIFICATION_HPP_INCLUDED_

// ISO C++ 98 headers.
#include <cmath>
#include <limits>
#include <vector>
#include <algorithm>

// Local headers.
#include "Solver.hpp"

namespace Control
{
  namespace AUV
  {
    namespace Depth
    {
      namespace MPC
      {
        //! Pitch controller of the autopilot (DUNE Control.AUV.Attitude):
        //! m = kp e + kd (r' - q) + I (kd (-q) without the reference
        //! derivative), I' = ki e, |I| <= ilim, |m| <= max_fin.
        struct PitchLoop
        {
          //! Proportional, integral and derivative gains.
          double kp, ki, kd;
          //! Integral limit (rad, no limit when not positive).
          double ilim;
          //! Largest fin command (rad).
          double max_fin;
          //! True when the derivative acts on the reference too.
          bool ref_rate;
        };

        //! Pitch model q' = -a u q - c sin(theta) + b u^2 m(t - tau) + dm.
        struct PitchModel
        {
          double a, c, b, tau;
        };

        //! Recorded samples of the pitch loop at the control period.
        struct PitchRecord
        {
          //! Pitch reference, pitch, pitch rate, fin command (rad, rad/s)
          //! and forward speed (m/s).
          std::vector<double> pref, theta, q, m, u;
        };

        //! Identification of the closed pitch loop from a test with a
        //! square wave on the pitch reference.
        //!
        //! - Output-error fit of the pitch model (a, c, b and one moment
        //!   bias dm per window) with the pitch controller simulated as
        //!   deployed, on windows of the record: the even windows are fitted
        //!   for each delay of the grid, the odd ones pick the delay (best
        //!   variance accounted for, with only their moment bias refitted).
        //! - Output-error fit of a second-order step response with delay
        //!   k wn^2 e^(-s tau) / (s^2 + 2 zeta wn s + wn^2) to the whole
        //!   record, with the delay on a grid, as an independent estimate of
        //!   the response time.
        //!
        //! Both are bounded least-squares problems solved to convergence
        //! with Levenberg-Marquardt.
        class Identification
        {
        public:
          //! Result of the pitch model fit.
          struct ModelFit
          {
            //! Fitted model.
            PitchModel model;
            //! Delay in control periods.
            unsigned delay;
            //! Moment bias of each fitted window (rad/s^2).
            std::vector<double> dm;
            //! Variance accounted for on the test windows (%).
            double vaf;
            //! True if the fit ran.
            bool valid;
          };

          //! Result of the second-order fit.
          struct StepFit
          {
            //! Gain, natural frequency (rad/s), damping, delay (s), offset (rad).
            double k, wn, zeta, tau, offset;
            //! Time for the step response to reach 63 % (s, NaN without a response).
            double t63;
          };

          //! Fit the pitch model.
          //! @param[in] rec record.
          //! @param[in] start first sample of the first window.
          //! @param[in] windows number of windows.
          //! @param[in] length samples per window, of which the first
          //! c_lead set the initial conditions.
          //! @param[in] pl pitch controller.
          //! @param[in] dt control period (s).
          //! @param[in] max_delay largest delay of the grid (control periods).
          //! @return fit.
          static ModelFit
          fitModel(const PitchRecord& rec, unsigned start, unsigned windows, unsigned length, const PitchLoop& pl,
                   double dt, unsigned max_delay)
          {
            ModelFit best;
            best.valid = false;
            best.vaf = -std::numeric_limits<double>::infinity();
            best.delay = 0;
            best.model.a = best.model.c = best.model.b = best.model.tau = 0.0;

            std::vector<unsigned> train;
            std::vector<unsigned> test;
            for (unsigned i = 0; i < windows; ++i)
              (i % 2 == 0 ? train : test).push_back(start + i * length);

            if (train.empty() || test.empty() || length <= c_lead || start + windows * length > rec.theta.size())
              return best;

            const unsigned nw = static_cast<unsigned>(train.size());
            const double starts[2][3] = {{2.0, 0.3, 1.5}, {1.0, 0.1, 0.3}};

            for (unsigned d = 0; d <= max_delay; d += 2)
            {
              ModelResidual res(rec, train, length, pl, dt, d);
              std::vector<double> lo(3 + nw, -1.0);
              std::vector<double> hi(3 + nw, 1.0);
              lo[0] = lo[1] = lo[2] = 0.0;
              hi[0] = 20.0;
              hi[1] = 20.0;
              hi[2] = 50.0;

              std::vector<double> xb;
              double cb = std::numeric_limits<double>::infinity();
              for (unsigned s = 0; s < 2; ++s)
              {
                std::vector<double> x(3 + nw, 0.0);
                for (unsigned i = 0; i < 3; ++i)
                  x[i] = starts[s][i];

                const double cost = minimise(res, x, lo, hi, res.size());
                if (cost < cb)
                {
                  cb = cost;
                  xb = x;
                }
              }

              PitchModel md;
              md.a = xb[0];
              md.c = xb[1];
              md.b = xb[2];
              md.tau = d * dt;
              const double v = testFit(rec, test, length, pl, dt, d, md);

              if (v > best.vaf)
              {
                best.vaf = v;
                best.model = md;
                best.delay = d;
                best.dm.assign(xb.begin() + 3, xb.end());
                best.valid = true;
              }
            }

            return best;
          }

          //! Fit the second-order step response to the whole record, for
          //! each delay of the grid; the lowest cost wins.
          //! @param[in] rec record (pitch reference and pitch).
          //! @param[in] start first sample.
          //! @param[in] count number of samples.
          //! @param[in] dt control period (s).
          //! @param[in] max_delay largest delay of the grid (control periods).
          //! @return fit.
          static StepFit
          fitStep(const PitchRecord& rec, unsigned start, unsigned count, double dt, unsigned max_delay)
          {
            const double starts[2][4] = {{1.0, 1.5, 0.9, 0.0}, {0.8, 0.5, 1.2, 0.0}};
            const double lo_v[4] = {0.1, 0.05, 0.2, -0.2};
            const double hi_v[4] = {2.0, 8.0, 4.0, 0.2};
            std::vector<double> lo(lo_v, lo_v + 4);
            std::vector<double> hi(hi_v, hi_v + 4);

            std::vector<double> xb;
            unsigned db = 0;
            double cb = std::numeric_limits<double>::infinity();
            for (unsigned d = 0; d <= max_delay; ++d)
            {
              StepResidual res(rec, start, count, dt, d);
              for (unsigned s = 0; s < 2; ++s)
              {
                std::vector<double> x(starts[s], starts[s] + 4);
                const double cost = minimise(res, x, lo, hi, count);
                if (cost < cb)
                {
                  cb = cost;
                  xb = x;
                  db = d;
                }
              }
            }

            StepFit f;
            f.k = xb[0];
            f.wn = xb[1];
            f.zeta = xb[2];
            f.tau = db * dt;
            f.offset = xb[3];
            f.t63 = stepT63(f.k, f.wn, f.zeta, f.tau);
            return f;
          }

          //! Time for the step response of the second-order fit to reach
          //! 63 % of its value at 40 s (Euler, 0.01 s).
          static double
          stepT63(double k, double wn, double zeta, double tau)
          {
            const double h = 0.01;
            const unsigned n = 4000;
            const long nd = Solver::roundEven(tau / h);
            std::vector<double> y(n, 0.0);
            double x = 0.0;
            double v = 0.0;
            for (unsigned i = 0; i < n; ++i)
            {
              const double u = (static_cast<long>(i) > nd) ? 1.0 : 0.0;
              const double acc = wn * wn * (k * u - x) - 2.0 * zeta * wn * v;
              x += h * v;
              v += h * acc;
              y[i] = x;
            }

            return firstCrossing(y, h);
          }

          //! Time for the closed pitch loop of a model to reach 63 % of its
          //! final value after a 5 degree step of the pitch reference
          //! (proportional-derivative pitch controller, no fin limit, Euler
          //! at 0.01 s for 30 s).
          //! @param[in] md model.
          //! @param[in] pl pitch controller.
          //! @param[in] speed forward speed (m/s).
          //! @return time (s).
          static double
          loopT63(const PitchModel& md, const PitchLoop& pl, double speed)
          {
            const double h = 0.01;
            const unsigned n = 3000;
            const unsigned nd = static_cast<unsigned>(Solver::roundEven(md.tau / h));
            const double r = 5.0 * c_pi / 180.0;
            std::vector<double> buf(nd + 1, 0.0);
            std::vector<double> y(n, 0.0);
            double th = 0.0;
            double q = 0.0;
            double rp = 0.0;
            unsigned head = 0;

            for (unsigned k = 0; k < n; ++k)
            {
              const double rr = (k > 0) ? r : 0.0;
              const double rd = (rr - rp) / h;
              rp = rr;
              const double m = pl.kp * (rr - th) + pl.kd * ((pl.ref_rate ? rd : 0.0) - q);
              // Delay register: the oldest element is the one acting.
              buf[head] = m;
              head = (head + 1) % (nd + 1);
              const double md_act = buf[head];
              const double qd = -md.a * speed * q - md.c * std::sin(th) + md.b * speed * speed * md_act;
              th += h * q;
              q += h * qd;
              y[k] = th / r;
            }

            return firstCrossing(y, h);
          }

          //! Variance accounted for (%).
          static double
          vaf(const std::vector<double>& y, const std::vector<double>& yh)
          {
            const size_t n = y.size();
            double my = 0.0;
            double me = 0.0;
            for (size_t i = 0; i < n; ++i)
            {
              my += y[i];
              me += y[i] - yh[i];
            }
            my /= static_cast<double>(n);
            me /= static_cast<double>(n);

            double vy = 0.0;
            double ve = 0.0;
            for (size_t i = 0; i < n; ++i)
            {
              vy += (y[i] - my) * (y[i] - my);
              ve += (y[i] - yh[i] - me) * (y[i] - yh[i] - me);
            }

            return 100.0 * (1.0 - ve / vy);
          }

          //! Bounded least squares, Levenberg-Marquardt with a forward
          //! difference Jacobian: minimises 1/2 |r(x)|^2 with lo <= x <= hi.
          //! Variables at a bound that the gradient pushes out, and
          //! variables without effect, are held for the step.
          //! @param[in] f residual function: f(x, r).
          //! @param[in,out] x initial guess, solution.
          //! @param[in] lo lower bounds.
          //! @param[in] hi upper bounds.
          //! @param[in] m number of residuals.
          //! @return cost at the solution.
          template <typename F>
          static double
          minimise(F& f, std::vector<double>& x, const std::vector<double>& lo, const std::vector<double>& hi, unsigned m)
          {
            const unsigned n = static_cast<unsigned>(x.size());
            for (unsigned i = 0; i < n; ++i)
              x[i] = Solver::trim(x[i], lo[i], hi[i]);

            std::vector<double> r(m), rt(m), xt(n), g(n), step(n);
            Matrix jac(m, n);
            Matrix a(n, n);
            Matrix l(n, n);
            std::vector<unsigned> idx;

            f(x, r);
            double cost = halfNorm(r);
            double lambda = 1e-3;

            for (unsigned it = 0; it < c_max_iterations; ++it)
            {
              // Jacobian.
              for (unsigned j = 0; j < n; ++j)
              {
                double h = c_diff * std::max(1.0, std::fabs(x[j]));
                if (x[j] + h > hi[j])
                  h = -h;
                xt = x;
                xt[j] += h;
                f(xt, rt);
                for (unsigned i = 0; i < m; ++i)
                  jac(i, j) = (rt[i] - r[i]) / h;
              }

              for (unsigned j = 0; j < n; ++j)
              {
                double s = 0.0;
                for (unsigned i = 0; i < m; ++i)
                  s += jac(i, j) * r[i];
                g[j] = s;
                for (unsigned k = 0; k <= j; ++k)
                {
                  double t = 0.0;
                  for (unsigned i = 0; i < m; ++i)
                    t += jac(i, j) * jac(i, k);
                  a(j, k) = t;
                  a(k, j) = t;
                }
              }

              idx.clear();
              for (unsigned j = 0; j < n; ++j)
              {
                if (!(a(j, j) > 0.0))
                  continue;
                if (x[j] <= lo[j] && g[j] > 0.0)
                  continue;
                if (x[j] >= hi[j] && g[j] < 0.0)
                  continue;
                idx.push_back(j);
              }

              if (idx.empty())
                break;

              const unsigned nf = static_cast<unsigned>(idx.size());
              bool improved = false;

              while (lambda < c_max_lambda)
              {
                Matrix af(nf, nf);
                for (unsigned i = 0; i < nf; ++i)
                {
                  for (unsigned k = 0; k < nf; ++k)
                    af(i, k) = a(idx[i], idx[k]);
                  af(i, i) += lambda * a(idx[i], idx[i]);
                }

                std::vector<double> d(nf);
                for (unsigned i = 0; i < nf; ++i)
                  d[i] = -g[idx[i]];

                if (!Solver::factorize(af, l, nf))
                {
                  lambda *= 4.0;
                  continue;
                }
                Solver::substitute(l, nf, &d[0]);

                xt = x;
                for (unsigned i = 0; i < nf; ++i)
                  xt[idx[i]] = Solver::trim(x[idx[i]] + d[i], lo[idx[i]], hi[idx[i]]);

                f(xt, rt);
                const double ct = halfNorm(rt);

                if (ct < cost)
                {
                  double dx = 0.0;
                  double nx = 0.0;
                  for (unsigned j = 0; j < n; ++j)
                  {
                    dx = std::max(dx, std::fabs(xt[j] - x[j]));
                    nx = std::max(nx, std::fabs(x[j]));
                  }

                  const double dc = cost - ct;
                  x = xt;
                  r = rt;
                  cost = ct;
                  lambda = std::max(lambda / 3.0, c_min_lambda);
                  improved = true;

                  if (dc <= c_tolerance * cost && dx <= c_tolerance * (1.0 + nx))
                    return cost;
                  break;
                }

                lambda *= 4.0;
              }

              if (!improved)
                break;
            }

            return cost;
          }

        private:
          //! Samples of a window that set the initial conditions.
          static const unsigned c_lead = 10;
          //! Integration substeps per control period.
          static const unsigned c_substeps = 5;
          //! Pi.
          static constexpr double c_pi = 3.14159265358979323846;
          //! Residual scale of the model fit: 1 degree.
          static constexpr double c_scale = 3.14159265358979323846 / 180.0;
          //! Relative step of the difference Jacobian (square root of the
          //! machine precision).
          static constexpr double c_diff = 1.4901161193847656e-08;
          //! Iteration limit and convergence tolerance of the least squares.
          static const unsigned c_max_iterations = 500;
          static constexpr double c_tolerance = 1e-15;
          //! Range of the damping of the least squares.
          static constexpr double c_min_lambda = 1e-12;
          static constexpr double c_max_lambda = 1e16;

          //! Half the squared norm.
          static double
          halfNorm(const std::vector<double>& r)
          {
            double s = 0.0;
            for (size_t i = 0; i < r.size(); ++i)
              s += r[i] * r[i];
            return 0.5 * s;
          }

          //! Index of the first value at or above 63 % of the last one,
          //! times the step (NaN when the last value is not positive).
          static double
          firstCrossing(const std::vector<double>& y, double h)
          {
            const double fin = y.back();
            if (!(fin > 0.0))
              return std::numeric_limits<double>::quiet_NaN();
            for (size_t i = 0; i < y.size(); ++i)
            {
              if (y[i] >= 0.632 * fin)
                return static_cast<double>(i) * h;
            }
            return 0.0;
          }

          //! Free run of the pitch loop over one window: the pitch
          //! controller acts on the recorded reference and the simulated
          //! pitch. The first c_lead samples set the integral of the pitch
          //! controller and the fin delay register.
          //! @param[in] rec record.
          //! @param[in] s0 first sample of the window.
          //! @param[in] length samples of the window.
          //! @param[in] pl pitch controller.
          //! @param[in] dt control period (s).
          //! @param[in] nd delay (control periods).
          //! @param[in] md model.
          //! @param[in] dm moment bias.
          //! @param[out] th simulated pitch (length - c_lead samples).
          static void
          simulate(const PitchRecord& rec, unsigned s0, unsigned length, const PitchLoop& pl, double dt, unsigned nd,
                   const PitchModel& md, double dm, double* th)
          {
            const unsigned n = length - c_lead;
            const unsigned b = s0 + c_lead;

            double ip = 0.0;
            double qm = 0.0;
            for (unsigned i = s0; i < b; ++i)
            {
              ip += rec.m[i] - pl.kp * (rec.pref[i] - rec.theta[i]);
              qm += rec.q[i];
            }
            ip /= static_cast<double>(c_lead);
            qm /= static_cast<double>(c_lead);
            if (!pl.ref_rate)
              ip += pl.kd * qm;
            if (pl.ilim > 0.0)
              ip = Solver::trim(ip, -pl.ilim, pl.ilim);

            // Delay register, oldest first.
            double buf[c_max_delay + 1];
            for (unsigned i = 0; i <= nd; ++i)
              buf[i] = rec.m[b];
            unsigned head = 0;

            double t = rec.theta[b];
            double q = rec.q[b];
            const double h = dt / static_cast<double>(c_substeps);

            for (unsigned k = 0; k < n; ++k)
            {
              th[k] = t;
              const double prd = (rec.pref[b + k] - rec.pref[b + k - 1]) / dt;
              const double dterm = pl.ref_rate ? (prd - q) : -q;
              const double e = rec.pref[b + k] - t;
              const double m = Solver::trim(pl.kp * e + pl.kd * dterm + ip, -pl.max_fin, pl.max_fin);
              ip += pl.ki * e * dt;
              if (pl.ilim > 0.0)
                ip = Solver::trim(ip, -pl.ilim, pl.ilim);

              buf[head] = m;
              head = (head + 1) % (nd + 1);
              const double mact = buf[head];

              if (k + 1 == n)
                break;

              const double u = speed(rec, b, n, k);
              for (unsigned j = 0; j < c_substeps; ++j)
              {
                const double qd = -md.a * u * q - md.c * std::sin(t) + md.b * u * u * mact + dm;
                t += h * q;
                q += h * qd;
              }
            }
          }

          //! Forward speed averaged over 20 samples (centred, reflected at
          //! the ends of the window).
          static double
          speed(const PitchRecord& rec, unsigned b, unsigned n, unsigned k)
          {
            double s = 0.0;
            for (int j = -10; j < 10; ++j)
            {
              int i = static_cast<int>(k) + j;
              if (i < 0)
                i = -i - 1;
              if (i >= static_cast<int>(n))
                i = 2 * static_cast<int>(n) - i - 1;
              s += rec.u[b + static_cast<unsigned>(i)];
            }
            return s / 20.0;
          }

          //! Largest delay of the model fit (control periods).
          static const unsigned c_max_delay = 40;

          //! Residuals of the model fit on the training windows:
          //! x = [a, c, b, dm of each window].
          struct ModelResidual
          {
            ModelResidual(const PitchRecord& rec, const std::vector<unsigned>& win, unsigned length,
                          const PitchLoop& pl, double dt, unsigned nd):
              m_rec(rec),
              m_win(win),
              m_length(length),
              m_pl(pl),
              m_dt(dt),
              m_nd(std::min(nd, c_max_delay))
            { }

            unsigned
            size(void) const
            {
              return static_cast<unsigned>(m_win.size()) * (m_length - c_lead);
            }

            void
            operator()(const std::vector<double>& x, std::vector<double>& r) const
            {
              PitchModel md;
              md.a = x[0];
              md.c = x[1];
              md.b = x[2];
              md.tau = m_nd * m_dt;
              const unsigned n = m_length - c_lead;
              for (size_t w = 0; w < m_win.size(); ++w)
              {
                double* out = &r[w * n];
                simulate(m_rec, m_win[w], m_length, m_pl, m_dt, m_nd, md, x[3 + w], out);
                for (unsigned k = 0; k < n; ++k)
                  out[k] = (out[k] - m_rec.theta[m_win[w] + c_lead + k]) / c_scale;
              }
            }

            const PitchRecord& m_rec;
            const std::vector<unsigned>& m_win;
            unsigned m_length;
            PitchLoop m_pl;
            double m_dt;
            unsigned m_nd;
          };

          //! Residuals of the test windows with the model fixed: x = dm of
          //! each window.
          struct BiasResidual
          {
            BiasResidual(const ModelResidual& base, const PitchModel& md):
              m_base(base),
              m_md(md)
            { }

            void
            operator()(const std::vector<double>& x, std::vector<double>& r) const
            {
              std::vector<double> full(3 + x.size());
              full[0] = m_md.a;
              full[1] = m_md.c;
              full[2] = m_md.b;
              std::copy(x.begin(), x.end(), full.begin() + 3);
              m_base(full, r);
            }

            const ModelResidual& m_base;
            PitchModel m_md;
          };

          //! Variance accounted for on the test windows, with the moment
          //! bias of each refitted.
          static double
          testFit(const PitchRecord& rec, const std::vector<unsigned>& test, unsigned length, const PitchLoop& pl,
                  double dt, unsigned nd, const PitchModel& md)
          {
            ModelResidual base(rec, test, length, pl, dt, nd);
            BiasResidual res(base, md);
            const unsigned nw = static_cast<unsigned>(test.size());
            std::vector<double> x(nw, 0.0);
            std::vector<double> lo(nw, -1.0);
            std::vector<double> hi(nw, 1.0);
            minimise(res, x, lo, hi, base.size());

            const unsigned n = length - c_lead;
            std::vector<double> y(nw * n);
            std::vector<double> yh(nw * n);
            for (unsigned w = 0; w < nw; ++w)
            {
              simulate(rec, test[w], length, pl, dt, base.m_nd, md, x[w], &yh[w * n]);
              for (unsigned k = 0; k < n; ++k)
                y[w * n + k] = rec.theta[test[w] + c_lead + k];
            }

            return vaf(y, yh);
          }

          //! Residuals of the second-order fit with a given delay:
          //! x = [k, wn, zeta, offset].
          struct StepResidual
          {
            StepResidual(const PitchRecord& rec, unsigned start, unsigned count, double dt, unsigned nd):
              m_rec(rec),
              m_start(start),
              m_count(count),
              m_dt(dt),
              m_nd(nd)
            { }

            void
            operator()(const std::vector<double>& x, std::vector<double>& r) const
            {
              const double k = x[0];
              const double wn = x[1];
              const double z = x[2];
              const long nd = static_cast<long>(m_nd);
              const double r0 = m_rec.pref[m_start];
              const double y0 = m_rec.theta[m_start];
              const double h = m_dt / static_cast<double>(c_substeps);
              double p = 0.0;
              double v = 0.0;
              for (unsigned i = 0; i < m_count; ++i)
              {
                const long j = std::max(static_cast<long>(i) - nd, 0L);
                const double u = m_rec.pref[m_start + static_cast<unsigned>(j)] - r0;
                for (unsigned s = 0; s < c_substeps; ++s)
                {
                  const double acc = wn * wn * (k * u - p) - 2.0 * z * wn * v;
                  p += h * v;
                  v += h * acc;
                }
                r[i] = p + y0 + x[3] - m_rec.theta[m_start + i];
              }
            }

            const PitchRecord& m_rec;
            unsigned m_start;
            unsigned m_count;
            double m_dt;
            unsigned m_nd;
          };
        };
      }
    }
  }
}

#endif
